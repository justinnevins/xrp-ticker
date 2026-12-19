// Battery guard. See battery.h.
#include "battery.h"

#include <Arduino.h>
#include <esp_sleep.h>
#include <esp_system.h>

#include "board.h"
#include "display_ui.h"
#include "serial_cmd.h"

namespace {

const float kNoReadingV = 2.5f;  // below this the divider is off or absent: ignore
const float kMaxV = 4.5f;        // above this it is not a single LiPo cell: ignore
const float kResumeV = 3.55f;    // needed to start again after a low-battery sleep or brownout
const uint64_t kSleepUs = 10ULL * 60 * 1000000;
const uint32_t kSampleMs = 30000;

float g_v = 0;
uint32_t g_lastMs = 0;

float g_rawLow = 0, g_rawHigh = 0;  // ADC mV with the divider switch LOW / HIGH (diagnostics)

float readOnce(int ctrlLevel) {
  digitalWrite(PIN_VBAT_CTRL, ctrlLevel);
  delay(5);
  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) sum += analogReadMilliVolts(PIN_VBAT_ADC);
  return sum / 16.0f;
}

bool plausible(float v) { return v >= kNoReadingV && v <= kMaxV; }

// Volts at the battery, or 0 when there is no usable reading. The switch level that turns the
// divider on differs by board revision, so read both. With the divider off the pin floats up,
// which reads far above any real cell voltage, so keep the reading that is in range (the lower
// one if both are).
float readVolts() {
  pinMode(PIN_VBAT_CTRL, OUTPUT);
  // Default 11 dB attenuation. With 2.5 dB the reading was right at boot but about 2.6x too
  // high once the ticker was running (calibration for one range applied to the other).
  g_rawLow = readOnce(LOW);
  g_rawHigh = readOnce(HIGH);
  pinMode(PIN_VBAT_CTRL, INPUT);  // divider off between reads
  float a = g_rawLow / 1000.0f * VBAT_DIVIDER;
  float b = g_rawHigh / 1000.0f * VBAT_DIVIDER;
#ifdef XRPT_BOARD_V4
  // V4: the divider is on only with the switch HIGH; the LOW reading wanders.
  return plausible(b) ? b : 0;
#endif
  bool pa = plausible(a), pb = plausible(b);
  if (pa && pb) return a < b ? a : b;
  if (pa) return a;
  if (pb) return b;
  return 0;
}

[[noreturn]] void sleepUntilCharged(float v) {
  xlog("battery low %.2f V: sleeping, next check in 10 min", v);
  displayLowBattery(v);
  delay(6000);
  displayOff();
  esp_sleep_enable_timer_wakeup(kSleepUs);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIN_BUTTON, 0);  // PRG wakes it early
  esp_deep_sleep_start();
  for (;;) {
  }
}

}  // namespace

// Only acts after a brownout (or after its own sleep): a board on USB with no battery can read
// any voltage here, and it never browns out, so it is never put to sleep by a bad reading.
void batteryBootCheck() {
  g_v = readVolts();
  g_lastMs = millis();
  esp_reset_reason_t r = esp_reset_reason();
  bool afterDip = r == ESP_RST_BROWNOUT || r == ESP_RST_DEEPSLEEP;
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) afterDip = false;  // PRG: start anyway
  xlog("battery %.2f V%s (adc %.0f/%.0f mV)", g_v, afterDip ? " after a power dip" : "", g_rawLow, g_rawHigh);
  if (afterDip && g_v > 0 && g_v < kResumeV) sleepUntilCharged(g_v);
}

void batteryLoop() {
  uint32_t now = millis();
  if (now - g_lastMs < kSampleMs) return;
  g_lastMs = now;
  g_v = readVolts();
}

void batteryJson(JsonObject parent) {
  JsonArray raw = parent["battery_adc_mv"].to<JsonArray>();  // [switch LOW, switch HIGH]
  raw.add((int)lroundf(g_rawLow));
  raw.add((int)lroundf(g_rawHigh));
  if (g_v > 0) {
    parent["battery_v"] = roundf(g_v * 100) / 100;
    parent["battery_pct"] = batteryPercent();
  } else {
    parent["battery_v"] = nullptr;
    parent["battery_pct"] = nullptr;
  }
}

float batteryVolts() { return g_v; }

int batteryPercent() {
  if (g_v <= 0) return -1;
  // Rough single-cell LiPo curve at light load.
  static const float v[] = {3.30f, 3.60f, 3.70f, 3.75f, 3.80f, 3.90f, 4.00f, 4.10f, 4.15f};
  static const int pc[] = {0, 10, 25, 40, 50, 65, 80, 95, 100};
  const int n = sizeof(v) / sizeof(v[0]);
  if (g_v <= v[0]) return 0;
  if (g_v >= v[n - 1]) return 100;
  for (int i = 1; i < n; i++) {
    if (g_v <= v[i]) return pc[i - 1] + (int)lroundf((g_v - v[i - 1]) / (v[i] - v[i - 1]) * (pc[i] - pc[i - 1]));
  }
  return 100;
}
