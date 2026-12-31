// XRP Ticker firmware entry point: boot sequence and the cooperative main loop.
#include <Arduino.h>
#include <esp_mac.h>

#include "battery.h"
#include "board.h"
#include "boot_log.h"
#include "button.h"
#include "config_schema.h"
#include "config_store.h"
#include "crash.h"
#include "display_ui.h"
#include "improv.h"
#include "jobs.h"
#include "mesh.h"
#include "net.h"
#include "serial_cmd.h"
#include "state.h"
#include "updater.h"
#include "web.h"
#include "xrpl_client.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif

namespace {

const uint32_t kSplashMs = 3000;
const uint32_t kResetHoldMs = 5000;

bool prgDown() { return digitalRead(PIN_BUTTON) == LOW; }

// Splash screen. Holding PRG for 5 s during or right after it wipes the saved
// configuration. Releasing earlier cancels. Never returns after a reset.
void splashAndResetCheck() {
  displaySplash();
  uint32_t t0 = millis();
  uint32_t heldSince = 0;
  int shown = 0;  // countdown value on screen, 0 = splash
  for (;;) {
    uint32_t now = millis();
    if (prgDown()) {
      if (!heldSince) heldSince = now ? now : 1;
      uint32_t held = now - heldSince;
      if (held >= kResetHoldMs) {
        displayResetCountdown(0);
        configErase();
        serialLine("XRPT LOG factory reset");
        delay(300);
        ESP.restart();
      }
      int left = (int)((kResetHoldMs - held + 999) / 1000);
      if (left != shown) {
        shown = left;
        displayResetCountdown(left);
      }
    } else if (heldSince) {
      heldSince = 0;
      shown = 0;
      displaySplash();
    }
    if (!heldSince && now - t0 >= kSplashMs) break;
    delay(20);
  }
}

}  // namespace

void setup() {
  serialBegin();
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char boot[96];
  snprintf(boot, sizeof(boot), "XRPT BOOT fw=%s board=%s mac=%02X%02X%02X%02X%02X%02X", FW_VERSION, BOARD_NAME, mac[0],
           mac[1], mac[2], mac[3], mac[4], mac[5]);
  serialLine(boot);

  char suffix[8];
  snprintf(suffix, sizeof(suffix), "%02x%02x", mac[4], mac[5]);
  cfgSetNameSuffix(suffix);

  bootLogBegin();
  crashBegin();
  stateInit();
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  displayBegin();
  batteryBootCheck();
  splashAndResetCheck();
  buttonBegin();

  netBegin();
  xrplBegin();
  jobsBegin();
  meshBegin();
  updaterBegin();
  webBegin();
}

void loop() {
  netLoop();
  improvLoop();
  stateLoop();
  bootLogLoop();
  batteryLoop();
  displayLoop();
  buttonLoop();
  webLoop();
  updaterLoop();
  delay(2);
}
