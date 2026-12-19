// OLED views, QR setup screen, toast, burn-in shift, brightness, night mode, rotation, alerts.
// Owns g_state.view, inverted, brightness and shownPair.
#pragma once
#include <Arduino.h>

void displayBegin();          // power (Vext), reset, init, flip per config
void displaySplash();         // "XRP Ticker <ver>" / "Hold PRG to reset"
void displayResetCountdown(int secondsLeft);  // "Reset in N..." during the splash hold; 0 clears
void displayLowBattery(float volts);  // "Battery low / Plug in USB-C"
void displayOff();            // panel and Vext off (before deep sleep)
void displayLoop();           // renders about 5 times a second
void displayNextView();       // A4
void displayNextPair();       // A5 (with toast "Pair: <label>")
void displayToast(const String &text, uint32_t ms = 1500);
void displaySetupHold(float progress);  // "Keep holding for setup" bar, 0..1; < 0 hides
void displayFrame(uint8_t out[1024]);   // copy of the frame buffer, SSD1306 page order

// Bold flashing full-screen alert (payment received, price level). Up to 4 wait in a queue.
// Each stays until PRG (or the web Dismiss) closes it, or after timeoutS when timeoutS > 0.
// led blinks the white LED with the flash. Safe to call from any task.
void displayAlert(const String &title, const String &big, const String &sub, uint32_t timeoutS, bool led);
bool displayAlertActive();
void displayAlertDismiss();  // closes the alert on screen; the next queued one follows
