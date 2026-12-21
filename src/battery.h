// Battery guard. On a nearly empty battery the boot surge (Wi-Fi, TLS, LoRa) pulls the voltage
// under the brownout level, the chip resets, the battery recovers a little at rest, and the
// ticker loops. Instead, after a brownout reset the ticker checks the battery before Wi-Fi and,
// when it is low, shows "Battery low" and sleeps until it is charged (checks every 10 minutes).
#pragma once
#include <ArduinoJson.h>

void batteryBootCheck();  // call after displayBegin(), before Wi-Fi; may not return (deep sleep)
void batteryLoop();       // samples every 30 s for /api/state
void batteryJson(JsonObject parent);  // parent["battery_v"]: volts, or null if not measured
float batteryVolts();      // last reading, 0 = none
int batteryPercent();      // rough charge 0..100 from volts, -1 = no reading
