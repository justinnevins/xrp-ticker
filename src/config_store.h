// NVS persistence (namespace "xrpt", key "cfg") and the one entry point for saving config.
#pragma once
#include <ArduinoJson.h>

#include <vector>

#include "config_schema.h"

// Loads the stored config into d. Returns true when NVS held a valid config,
// false when defaults were written into d (first boot or after reset).
bool configLoad(JsonDocument &d);
bool configSave(const JsonDocument &d);
void configErase();  // erases namespace "xrpt"

struct ApplyResult {
  bool ok = false;
  bool reboot = false;
  std::vector<CfgError> errs;
};

// Action A1: merge incoming into the live config (merge rules), validate, save to NVS,
// update g_cfgDoc/g_cfg and the pair slots under the state lock. Does not reboot:
// the caller replies first, then calls scheduleReboot(1500) when result.reboot.
ApplyResult configApply(JsonVariantConst incoming);

// Live config as JSON with secrets masked ("********" when set, "" when empty).
String configJsonMasked();
