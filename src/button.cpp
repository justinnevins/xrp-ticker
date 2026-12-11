// PRG button gestures (GPIO 0, active low, non-blocking).
#include "button.h"

#include "board.h"
#include "display_ui.h"
#include "net.h"

static const uint32_t kDebounceMs = 30;
static const uint32_t kShortMs = 600;
static const uint32_t kOverlayMs = 3000;
static const uint32_t kSetupMs = 8000;

static bool gStable = false;     // debounced: true = pressed
static bool gRaw = false;
static uint32_t gRawSince = 0;
static uint32_t gPressedAt = 0;
static bool gSetupDone = false;  // 8 s reached for this press
static bool gForAlert = false;   // press started while an alert was on screen: it only closes the alert

void buttonBegin() {
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  gRaw = gStable = (digitalRead(PIN_BUTTON) == LOW);
  gRawSince = millis();
}

bool buttonPressed() { return gStable; }

void buttonLoop() {
  uint32_t now = millis();
  bool raw = (digitalRead(PIN_BUTTON) == LOW);
  if (raw != gRaw) {
    gRaw = raw;
    gRawSince = now;
  }
  if (gRaw != gStable && now - gRawSince >= kDebounceMs) {
    gStable = gRaw;
    if (gStable) {
      gPressedAt = now;
      gSetupDone = false;
      gForAlert = displayAlertActive();
    } else {
      uint32_t held = now - gPressedAt;
      displaySetupHold(-1);
      if (!gSetupDone && gForAlert) {
        displayAlertDismiss();
      } else if (!gSetupDone) {
        if (held < kShortMs)
          displayNextView();
        else if (held < kSetupMs)
          displayNextPair();
      }
      gSetupDone = false;
    }
  }
  if (gStable && !gSetupDone) {
    uint32_t held = now - gPressedAt;
    if (held >= kSetupMs) {
      gSetupDone = true;
      displaySetupHold(-1);
      if (netInSetup() && netSetupManual())
        netExitSetup();
      else
        netEnterSetup(true);
    } else if (held >= kOverlayMs) {
      displaySetupHold((float)(held - kOverlayMs) / (float)(kSetupMs - kOverlayMs));
    }
  }
}
