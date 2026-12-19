// Restart history: why the last few boots happened and how long the run before each one lasted.
// A crash leaves a core dump, but a power dip (brownout) or a pulled plug leaves nothing, so this
// is how a reboot loop on a weak power supply shows up in /api/state.
#pragma once
#include <ArduinoJson.h>

void bootLogBegin();               // records this boot; call once, early in setup()
void bootLogLoop();                // keeps the run time of the current boot (cheap; RAM only)
void bootLogJson(JsonObject parent);  // sets parent["boots"] (newest first) and parent["boot_count"]
const char *resetReasonText(int reason);  // esp_reset_reason_t -> "POWERON", "BROWNOUT", ...
