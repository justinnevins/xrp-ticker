// Wi-Fi station with backoff, setup hotspot (AP+STA, WPA2 PIN, captive DNS), mDNS, SNTP, scans.
// Owns g_state.mode, wifi and setup fields.
#pragma once
#include <Arduino.h>

void netBegin();  // first-setup SETUP when no SSID, else CONNECTING
void netLoop();   // call often from the main loop (DNS, state machine, retries, time)

void netEnterSetup(bool manual);  // A6
void netExitSetup();              // A6: back to CONNECTING
bool netInSetup();
bool netSetupManual();
void netNoteActivity();           // web/API activity in SETUP (resets the 15 min idle timer)

// Improv: try new credentials without rebooting. 0 idle, 1 connecting, 2 connected, 3 failed.
void netTryCredentials(const String &ssid, const String &pass);
int netTryStatus();

// Async scan for the scan job: start, then poll. Result JSON:
// {"networks":[{"ssid","rssi","secure"}]} deduped by SSID, strongest first, max 20.
bool netScanStart();
bool netScanPoll(String &resultJson);  // true when done

bool netTimeValid();  // SNTP time is set
