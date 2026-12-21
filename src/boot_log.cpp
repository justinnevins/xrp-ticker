// Restart history kept in NVS. See boot_log.h.
#include "boot_log.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_attr.h>
#include <esp_system.h>
#include <esp_timer.h>

#include "serial_cmd.h"

namespace {

const char *kNs = "xrptboot";
const int kKeep = 8;
const uint32_t kMagic = 0x58525442;  // "XRTB"
const uint16_t kUnknown = 0xFFFF;

struct Entry {
  uint8_t reason;     // esp_reset_reason_t
  uint8_t pad;
  uint16_t prevRunS;  // how long the run before this boot lasted, seconds (capped), kUnknown if lost
};

// Survives software, panic and watchdog resets (and usually brownouts); lost on power-on.
RTC_NOINIT_ATTR uint32_t r_magic;
RTC_NOINIT_ATTR uint32_t r_runS;

Entry g_log[kKeep];
int g_n = 0;  // valid entries, newest first
uint32_t g_count = 0;
uint32_t g_lastTickMs = 0;

}  // namespace

const char *resetReasonText(int reason) {
  switch ((esp_reset_reason_t)reason) {
    case ESP_RST_POWERON: return "POWERON";
    case ESP_RST_SW: return "SW";
    case ESP_RST_PANIC: return "PANIC";
    case ESP_RST_INT_WDT: return "INT_WDT";
    case ESP_RST_TASK_WDT: return "TASK_WDT";
    case ESP_RST_WDT: return "WDT";
    case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
    case ESP_RST_BROWNOUT: return "BROWNOUT";
    case ESP_RST_EXT: return "EXT";
    case ESP_RST_SDIO: return "SDIO";
    default: return "UNKNOWN";
  }
}

void bootLogBegin() {
  Entry e;
  e.reason = (uint8_t)esp_reset_reason();
  e.pad = 0;
  if (e.reason != ESP_RST_POWERON && r_magic == kMagic) {
    e.prevRunS = r_runS >= kUnknown ? kUnknown - 1 : (uint16_t)r_runS;
  } else {
    e.prevRunS = kUnknown;
  }
  r_magic = kMagic;
  r_runS = 0;

  Preferences p;
  if (p.begin(kNs, false)) {
    Entry old[kKeep];
    size_t got = p.getBytes("log", old, sizeof(old));
    int n = (int)(got / sizeof(Entry));
    g_log[0] = e;
    g_n = 1;
    for (int i = 0; i < n && g_n < kKeep; i++) g_log[g_n++] = old[i];
    p.putBytes("log", g_log, g_n * sizeof(Entry));
    g_count = p.getUInt("count", 0) + 1;
    p.putUInt("count", g_count);
    p.end();
  } else {
    g_log[0] = e;
    g_n = 1;
  }
  xlog("boot #%u reason=%s prev_run_s=%d", (unsigned)g_count, resetReasonText(e.reason),
       e.prevRunS == kUnknown ? -1 : (int)e.prevRunS);
}

void bootLogLoop() {
  uint32_t now = millis();
  if (now - g_lastTickMs < 1000) return;
  g_lastTickMs = now;
  r_runS = (uint32_t)(esp_timer_get_time() / 1000000LL);
}

void bootLogJson(JsonObject parent) {
  parent["boot_count"] = g_count;
  JsonArray a = parent["boots"].to<JsonArray>();
  for (int i = 0; i < g_n; i++) {
    JsonObject o = a.add<JsonObject>();
    o["reason"] = resetReasonText(g_log[i].reason);
    if (g_log[i].prevRunS == kUnknown) {
      o["prev_run_s"] = nullptr;
    } else {
      o["prev_run_s"] = g_log[i].prevRunS;
    }
  }
}
