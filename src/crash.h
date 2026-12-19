// Last crash report: the summary of the core dump the system saved to flash, so a crash can be
// read from /api/state without a USB cable. Decode the backtrace with the release's firmware.elf.
#pragma once
#include <ArduinoJson.h>

void crashBegin();                 // reads the saved dump once at boot and logs it
void crashJson(JsonObject parent);  // sets parent["last_crash"] to {"task","cause","pc","bt","elf","this_fw"} or null
bool crashClear();                 // erases the saved dump
