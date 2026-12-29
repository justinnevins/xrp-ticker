// NVS persistence of the config JSON and the single entry point that applies a config change.
#include "config_store.h"

#include <Preferences.h>

#include "state.h"
#include "xrpl_client.h"

static const char *kNs = "xrpt";
static const char *kKey = "cfg";

bool configLoad(JsonDocument &d) {
  String stored;
  {
    Preferences prefs;
    if (prefs.begin(kNs, true)) {
      stored = prefs.getString(kKey, "");
      prefs.end();
    }
  }
  if (stored.length() > 0) {
    JsonDocument tmp;
    if (deserializeJson(tmp, stored) == DeserializationError::Ok && tmp.is<JsonObject>()) {
      // Merge over the defaults so a config saved by older firmware gains new keys
      // (with their defaults) instead of failing validation and being reset.
      std::vector<CfgError> errs;
      JsonDocument merged;
      if (cfgMerge(JsonVariantConst(), tmp.as<JsonVariantConst>(), merged, errs)) {
        d = merged;
        return true;
      }
    }
  }
  cfgDefaults(d);
  return false;
}

bool configSave(const JsonDocument &d) {
  String json;
  serializeJson(d, json);
  Preferences prefs;
  if (!prefs.begin(kNs, false)) return false;
  size_t n = prefs.putString(kKey, json);
  prefs.end();
  return n == json.length();
}

void configErase() {
  Preferences prefs;
  if (prefs.begin(kNs, false)) {
    prefs.clear();
    prefs.end();
  }
}

static String subtree(const JsonDocument &d, const char *key) {
  String s;
  serializeJson(d[key], s);
  return s;
}

static String pairsIdentity(const JsonDocument &d) {
  String s;
  for (JsonVariantConst p : d["pairs"].as<JsonArrayConst>()) {
    s += (const char *)(p["currency"] | "");
    s += "/";
    s += (const char *)(p["issuer"] | "");
    if (p["flip"] | false) s += "/flip";
    s += ";";
  }
  return s;
}

ApplyResult configApply(JsonVariantConst incoming) {
  ApplyResult r;
  bool liveChange = false;
  {
    StateGuard g;
    JsonDocument merged;
    std::vector<CfgError> errs;
    if (!cfgMerge(g_cfgDoc.as<JsonVariantConst>(), incoming, merged, errs)) {
      r.errs = errs;
      return r;
    }
    if (!configSave(merged)) {
      r.errs.push_back(CfgError{"", "Could not save the configuration"});
      return r;
    }
    r.reboot = cfgNeedsReboot(g_cfgDoc.as<JsonVariantConst>(), merged.as<JsonVariantConst>());

    // Price history is reset only when the set of markets changes, not when a label,
    // symbol or alert level is edited.
    bool pairsChanged = pairsIdentity(g_cfgDoc) != pairsIdentity(merged);
    liveChange = subtree(g_cfgDoc, "pairs") != subtree(merged, "pairs") ||
                 subtree(g_cfgDoc, "price_source") != subtree(merged, "price_source") ||
                 subtree(g_cfgDoc, "wallets") != subtree(merged, "wallets") ||
                 subtree(g_cfgDoc, "alerts") != subtree(merged, "alerts") ||
                 subtree(g_cfgDoc, "payments") != subtree(merged, "payments");

    g_cfgDoc = merged;
    cfgToStruct(g_cfgDoc.as<JsonVariantConst>(), g_cfg);

    int n = (int)g_cfg.pairs.size();
    if (n > CFG_MAX_PAIRS) n = CFG_MAX_PAIRS;
    if (pairsChanged) {
      for (int i = 0; i < CFG_MAX_PAIRS; i++) {
        g_state.pairs[i] = PairState();
        if (i < n) g_state.pairs[i].hist.reset(g_cfg.alertWindowMin);
      }
      g_state.pairCount = n;
      if (g_state.shownPair >= n) g_state.shownPair = 0;
    } else {
      for (int i = 0; i < g_state.pairCount; i++) g_state.pairs[i].hist.setWindow(g_cfg.alertWindowMin);
    }
    g_state.firstSetup = g_cfg.wifiSsid.empty();
    r.ok = true;
  }
  if (r.ok && !r.reboot && liveChange) xrplReconfigure();
  return r;
}

String configJsonMasked() {
  JsonDocument copy;
  {
    StateGuard g;
    copy = g_cfgDoc;
  }
  cfgMask(copy);
  String out;
  serializeJson(copy, out);
  return out;
}
