// Shared runtime state: snapshot, live config, mutex, /api/state JSON, deferred reboot.
#include "state.h"

#include "battery.h"
#include "boot_log.h"
#include "crash.h"
#include "mesh.h"
#include "updater.h"

#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <math.h>

#include "board.h"
#include "config_store.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif

Snapshot g_state;
JsonDocument g_cfgDoc;
Config g_cfg;

static SemaphoreHandle_t s_mtx = nullptr;
static bool s_receiveOnly = false;
static volatile bool s_rebootPending = false;
static volatile uint32_t s_rebootAtMs = 0;

void stateLock() {
  if (!s_mtx) s_mtx = xSemaphoreCreateRecursiveMutex();
  xSemaphoreTakeRecursive(s_mtx, portMAX_DELAY);
}

void stateUnlock() {
  if (s_mtx) xSemaphoreGiveRecursive(s_mtx);
}

bool stateReceiveOnly() { return s_receiveOnly; }

int statePairCount() {
  if (s_receiveOnly) return g_state.pairCount;
  int cfg = (int)g_cfg.pairs.size();
  return g_state.pairCount < cfg ? g_state.pairCount : cfg;
}

String statePairLabel(int idx) {
  if (idx < 0 || idx >= statePairCount()) return "";
  return s_receiveOnly ? g_state.rx[idx].label.c_str() : g_cfg.pairs[idx].label.c_str();
}

void stateInit() {
  if (!s_mtx) s_mtx = xSemaphoreCreateRecursiveMutex();
  JsonDocument loaded;
  configLoad(loaded);
  StateGuard g;
  g_cfgDoc = loaded;
  cfgToStruct(g_cfgDoc.as<JsonVariantConst>(), g_cfg);
  s_receiveOnly = g_cfg.meshReceive;
  // A receive-only ticker learns its pairs from the sender.
  int n = s_receiveOnly ? 0 : (int)g_cfg.pairs.size();
  if (n > CFG_MAX_PAIRS) n = CFG_MAX_PAIRS;
  g_state.pairCount = n;
  for (int i = 0; i < CFG_MAX_PAIRS; i++) {
    g_state.pairs[i] = PairState();
    if (i < n) g_state.pairs[i].hist.reset(g_cfg.alertWindowMin);
  }
  g_state.shownPair = 0;
  g_state.firstSetup = g_cfg.wifiSsid.empty();
  g_state.wifiSsid = g_cfg.wifiSsid.c_str();
  g_state.brightness = (uint8_t)g_cfg.brightness;
}

const char *resetReasonName() { return resetReasonText(esp_reset_reason()); }

static void setNum(JsonObject o, const char *key, double v) {
  if (isfinite(v)) {
    o[key] = v;
  } else {
    o[key] = nullptr;
  }
}

static const char *modeName(Mode m) {
  switch (m) {
    case Mode::Run: return "run";
    case Mode::Setup: return "setup";
    default: return "connecting";
  }
}

static const char *tlsName(NodeTls t) {
  switch (t) {
    case NodeTls::Verified: return "verified";
    case NodeTls::Unverified: return "unverified";
    default: return "none";
  }
}

String stateJson() {
  JsonDocument d;
  String out;
  {
    StateGuard g;
    const Snapshot &s = g_state;
    d["fw"] = String(FW_VERSION);
    d["board"] = String(BOARD_NAME);
    d["name"] = String(g_cfg.name.c_str());
    d["default_name"] = String(cfgEffectiveName(kDefaultDeviceName, cfgNameSuffix()).c_str());
    d["mode"] = modeName(s.mode);

    JsonObject wifi = d["wifi"].to<JsonObject>();
    wifi["ssid"] = s.wifiSsid;
    wifi["rssi"] = s.rssi;
    wifi["ip"] = s.ip;

    if (s.mode == Mode::Setup) {
      JsonObject setup = d["setup"].to<JsonObject>();
      setup["ssid"] = s.apSsid;
      setup["pin"] = s.apPin;
    }

    updaterStateJson(d["update"].to<JsonObject>());

    JsonObject node = d["node"].to<JsonObject>();
    node["url"] = s.nodeUrl;
    // TLS mode describes a live link only; while connecting there is none yet.
    node["tls"] = s.nodeConnected ? tlsName(s.tls) : "none";
    node["connected"] = s.nodeConnected;
    node["ledger"] = s.ledger;
    node["ms"] = s.pingMs;

    int idx = s.shownPair;
    if (idx < 0 || idx >= s.pairCount) idx = 0;
    const PairState &p = s.pairs[idx];
    JsonObject pair = d["pair"].to<JsonObject>();
    pair["index"] = idx;
    pair["label"] = statePairLabel(idx);
    setNum(pair, "bid", p.bid);
    setNum(pair, "ask", p.ask);
    setNum(pair, "amm", p.amm);
    setNum(pair, "mid", p.mid);
    pair["source"] = price::sourceName(p.source);
    setNum(pair, "pct", p.pct);
    if (p.updatedMs != 0) {
      pair["updated_s"] = (uint32_t)((millis() - p.updatedMs) / 1000);
    } else {
      pair["updated_s"] = nullptr;
    }

    JsonObject pf = d["portfolio"].to<JsonObject>();
    pf["xrp"] = s.portfolioXrp;
    bool flipped = !s_receiveOnly && idx < (int)g_cfg.pairs.size() && g_cfg.pairs[idx].flip;
    double rate = price::quotePerXrp(p.mid, flipped);
    if (isfinite(rate)) {
      pf["value"] = s.portfolioXrp * rate;
    } else {
      pf["value"] = nullptr;
    }
    pf["loaded"] = s.portfolioLoaded;

    JsonObject disp = d["display"].to<JsonObject>();
    disp["view"] = s.view;
    disp["inverted"] = s.inverted;
    disp["brightness"] = s.brightness;

    d["alert"] = s.inverted;
    if (s.overlayOn) {
      JsonObject ov = d["overlay"].to<JsonObject>();
      ov["title"] = s.overlayTitle;
      ov["big"] = s.overlayBig;
      ov["sub"] = s.overlaySub;
      ov["queued"] = s.overlayQueued;
    } else {
      d["overlay"] = nullptr;
    }
    meshStateJson(d["mesh"].to<JsonObject>());
    d["uptime_s"] = (uint32_t)(esp_timer_get_time() / 1000000LL);
    d["heap"] = (uint32_t)ESP.getFreeHeap();
    d["reset_reason"] = resetReasonName();
    crashJson(d.as<JsonObject>());
    bootLogJson(d.as<JsonObject>());
    batteryJson(d.as<JsonObject>());
    serializeJson(d, out);
  }
  return out;
}

void scheduleReboot(uint32_t delayMs) {
  s_rebootAtMs = millis() + delayMs;
  s_rebootPending = true;
}

void stateLoop() {
  if (s_rebootPending && (int32_t)(millis() - s_rebootAtMs) >= 0) {
    s_rebootPending = false;
    updaterBeforeRestart();
    ESP.restart();
  }
}
