// Device updates: asks xrpticker.com for a newer version, installs a signed image on request,
// and keeps a new version only after it has proved itself (otherwise the old one returns).
#pragma once
#include <ArduinoJson.h>

void updaterBegin();
void updaterLoop();          // from the main loop
void updaterCheck();         // ask now; runs in the background
bool updaterInstall();       // install the version found; false when there is none or one is running
bool updaterBusy();          // checking or installing
bool updaterOnTrial();       // this version is not confirmed yet
void updaterBeforeRestart(); // a restart someone asked for must not undo the new version
void updaterStateJson(JsonObject o);
