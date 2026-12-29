// Wi-Fi station and setup hotspot state machine, captive DNS, mDNS, SNTP and network scans.
// Everything here is polled from netLoop(); no call blocks.
#include "net.h"

#include <DNSServer.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <time.h>

#include <algorithm>
#include <vector>

#include "serial_cmd.h"
#include "state.h"

static const uint32_t kJoinTimeoutMs = 20000;
static const uint32_t kSetupRetryMs = 300000;
static const uint32_t kSetupIdleMs = 15UL * 60UL * 1000UL;
static const uint32_t kLostToSetupMs = 300000;
static const uint32_t kInfoEveryMs = 2000;
static const uint32_t kConnectRetryMs = 2000;
static const uint32_t kReceiveRetryMs = 60000;  // receive-only: pause between failed joins
static const uint32_t kNotFoundMs = 8000;       // several saved networks: give up early on an absent one
static const uint32_t kRoamAfterMs = 60000;     // several saved networks: try the others when lost this long
static const uint8_t kReasonNoApFound = 201;
static const uint8_t kReasonAssocLeave = 8;

static const IPAddress kApIp(192, 168, 4, 1);
static const IPAddress kApMask(255, 255, 255, 0);

static SemaphoreHandle_t s_mtx = nullptr;  // guards the try and scan variables
static DNSServer s_dns;
static bool s_dnsUp = false;
static bool s_apUp = false;

static volatile Mode s_mode = Mode::Connecting;
static volatile bool s_manual = false;
static volatile uint8_t s_reqEnter = 0;  // 0 none, 1 auto, 2 manual
static volatile bool s_reqExit = false;
static volatile uint32_t s_lastActivity = 0;

// Wi-Fi event flags (written by the event task, consumed by netLoop).
static volatile uint8_t s_lastReason = 0;
static volatile bool s_discFlag = false;
static volatile bool s_gotIpFlag = false;

// CONNECTING and SETUP join bookkeeping.
static bool s_joining = false;
static uint32_t s_joinStart = 0;
static uint32_t s_lastConnTry = 0;
static int s_failures = 0;
static uint32_t s_nextSetupRetry = 0;
static size_t s_cand = 0;       // index of the saved network being tried or in use
static size_t s_setupTries = 0; // networks tried in this SETUP retry round

// RUN: Wi-Fi loss handling.
static uint32_t s_lostSince = 0;
static uint32_t s_nextReconnect = 0;
static uint32_t s_backoffMs = 1000;

static uint32_t s_lastInfo = 0;
static bool s_mdnsUp = false;
static bool s_sntpStarted = false;
static String s_tzApplied;

// Improv credential try.
static volatile int s_tryState = 0;  // 0 idle, 1 connecting, 2 connected, 3 failed
static bool s_tryPending = false;
static bool s_tryActive = false;
static String s_trySsid, s_tryPass;
static uint32_t s_tryStart = 0;
static uint32_t s_tryLastConn = 0;

// Scan.
static bool s_scanActive = false;
static bool s_scanReady = false;
static String s_scanJson;

static void onWifiEvent(arduino_event_id_t event, arduino_event_info_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    s_lastReason = info.wifi_sta_disconnected.reason;
    s_discFlag = true;
  } else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
    s_gotIpFlag = true;
  }
}

struct NetCfg {
  String ssid, pass, name, tz;
  std::vector<std::pair<String, String>> nets;  // every saved network, first one included
};

static NetCfg loadCfg() {
  NetCfg c;
  StateGuard g;
  c.ssid = g_cfg.wifiSsid.c_str();
  c.pass = g_cfg.wifiPass.c_str();
  if (c.ssid.length() > 0) c.nets.push_back({c.ssid, c.pass});
  for (const WifiNet &w : g_cfg.wifiMore) c.nets.push_back({String(w.ssid.c_str()), String(w.pass.c_str())});
  c.name = g_cfg.name.c_str();
  c.tz = g_cfg.tz.c_str();
  return c;
}

static void setMode(Mode m) {
  s_mode = m;
  StateGuard g;
  g_state.mode = m;
}

static bool staConnected() { return WiFi.status() == WL_CONNECTED; }

static void staStop() { WiFi.disconnect(false, false, 0); }

static void beginJoin(const String &ssid, const String &pass) {
  s_lastReason = 0;
  s_discFlag = false;
  WiFi.begin(ssid.c_str(), pass.length() > 0 ? pass.c_str() : nullptr);
  s_lastConnTry = millis();
}

static void joinSaved(const NetCfg &c) {
  if (s_cand >= c.nets.size()) s_cand = 0;
  beginJoin(c.nets[s_cand].first, c.nets[s_cand].second);
}

// The join in progress is over: timed out, or (with other networks to try) not in range.
static bool joinFailed(const NetCfg &c, uint32_t now) {
  uint32_t waited = now - s_joinStart;
  return waited >= kJoinTimeoutMs || (c.nets.size() > 1 && waited >= kNotFoundMs && s_lastReason == kReasonNoApFound);
}

// While a join is in progress, nudge the driver again if the first attempt was refused.
static void nudgeJoin(uint32_t now) {
  if (s_discFlag && s_lastReason != kReasonAssocLeave && (uint32_t)(now - s_lastConnTry) >= kConnectRetryMs) {
    s_discFlag = false;
    s_lastConnTry = now;
    esp_wifi_connect();
  }
}

static void leaveApServices() {
  if (s_dnsUp) {
    s_dns.stop();
    s_dnsUp = false;
  }
  if (s_apUp) {
    WiFi.softAPdisconnect(true);
    s_apUp = false;
  }
  StateGuard g;
  g_state.apSsid = "";
  g_state.apPin = "";
  g_state.setupManual = false;
}

static void applyTz(const String &tz) {
  setenv("TZ", tz.c_str(), 1);
  tzset();
  s_tzApplied = tz;
}

static void refreshInfo(uint32_t now, bool force) {
  if (!force && (uint32_t)(now - s_lastInfo) < kInfoEveryMs) return;
  s_lastInfo = now;
  bool conn = staConnected();
  String ip, ssid;
  int rssi = 0;
  if (conn) {
    ip = WiFi.localIP().toString();
    rssi = WiFi.RSSI();
    ssid = WiFi.SSID();
  }
  String tz;
  {
    StateGuard g;
    if (conn) {
      g_state.ip = ip;
      g_state.rssi = rssi;
      g_state.wifiSsid = ssid;
    } else {
      g_state.rssi = 0;
      if (g_state.mode != Mode::Run) g_state.wifiSsid = g_cfg.wifiSsid.c_str();
      if (g_state.mode == Mode::Setup) {
        g_state.ip = kApIp.toString();
      } else if (g_state.mode == Mode::Connecting) {
        g_state.ip = "";
      }
    }
    tz = g_cfg.tz.c_str();
  }
  if (s_sntpStarted && tz != s_tzApplied) applyTz(tz);
}

static void startTime(const String &tz) {
  if (!s_sntpStarted) {
    configTzTime(tz.c_str(), "pool.ntp.org");
    s_sntpStarted = true;
    s_tzApplied = tz;
  } else if (tz != s_tzApplied) {
    applyTz(tz);
  }
}

static void enterConnecting() {
  leaveApServices();
  s_joining = false;
  s_failures = 0;
  setMode(Mode::Connecting);
  refreshInfo(millis(), true);
}

static void enterRun() {
  leaveApServices();
  NetCfg c = loadCfg();
  s_joining = false;
  s_failures = 0;
  s_lostSince = 0;
  s_backoffMs = 1000;
  if (s_mdnsUp) {
    MDNS.end();
    s_mdnsUp = false;
  }
  if (c.name.length() > 0 && MDNS.begin(c.name.c_str())) {
    MDNS.addService("http", "tcp", 80);
    s_mdnsUp = true;
  }
  startTime(c.tz);
  setMode(Mode::Run);
  refreshInfo(millis(), true);
}

static void enterSetup(bool manual) {
  uint32_t now = millis();
  if (s_mode == Mode::Setup) {
    if (manual && !s_manual) {
      s_manual = true;
      s_lastActivity = now;
      StateGuard g;
      g_state.setupManual = true;
    }
    return;
  }
  uint8_t mac[6] = {0};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char ssid[16];
  snprintf(ssid, sizeof(ssid), "XRPT-%02X%02X", mac[4], mac[5]);
  char pin[12];
  snprintf(pin, sizeof(pin), "%08lu", (unsigned long)(esp_random() % 100000000UL));

  if (!staConnected()) staStop();
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(kApIp, kApIp, kApMask);
  WiFi.softAP(ssid, pin, 1, 0, 4);
  s_apUp = true;
  s_dns.start(53, "*", kApIp);
  s_dnsUp = true;

  s_manual = manual;
  s_joining = false;
  s_lastActivity = now;
  s_nextSetupRetry = now + kSetupRetryMs;
  s_setupTries = 0;
  {
    StateGuard g;
    g_state.setupManual = manual;
    g_state.apSsid = ssid;
    g_state.apPin = pin;
  }
  setMode(Mode::Setup);
  refreshInfo(now, true);
}

static void failJoin() {
  xlog("wifi fail reason=%d", (int)s_lastReason);
  staStop();
}

static void loopConnecting(uint32_t now) {
  if (s_tryState == 1) return;
  if (staConnected()) {
    enterRun();
    return;
  }
  NetCfg c = loadCfg();
  // A receive-only ticker works without Wi-Fi, so it never opens the hotspot by itself.
  bool rxOnly = stateReceiveOnly();
  if (c.nets.empty()) {
    if (!rxOnly) enterSetup(false);
    return;
  }
  if (!s_joining) {
    // Receive-only: pause after each full round of the saved networks.
    if (rxOnly && s_failures > 0 && s_cand == 0 && (uint32_t)(now - s_joinStart) < kJoinTimeoutMs + kReceiveRetryMs) return;
    joinSaved(c);
    s_joining = true;
    s_joinStart = now;
    return;
  }
  nudgeJoin(now);
  if (joinFailed(c, now)) {
    failJoin();
    s_joining = false;
    s_failures++;
    s_cand = (s_cand + 1) % c.nets.size();
    if (s_failures >= (int)std::max<size_t>(2, c.nets.size()) && !rxOnly) enterSetup(false);
  }
}

static void loopSetup(uint32_t now) {
  if (s_manual) {
    if ((uint32_t)(now - s_lastActivity) >= kSetupIdleMs) enterConnecting();
    return;
  }
  if (s_tryState == 1) return;
  if (staConnected()) {
    enterRun();
    return;
  }
  if (s_joining) {
    nudgeJoin(now);
    NetCfg c = loadCfg();
    if (joinFailed(c, now)) {
      failJoin();
      s_joining = false;
      // Go through every saved network before waiting for the next round.
      bool more = ++s_setupTries < c.nets.size();
      if (!c.nets.empty()) s_cand = (s_cand + 1) % c.nets.size();
      if (!more) s_setupTries = 0;
      s_nextSetupRetry = now + (more ? kConnectRetryMs : kSetupRetryMs);
    }
    return;
  }
  if ((int32_t)(now - s_nextSetupRetry) >= 0) {
    NetCfg c = loadCfg();
    if (c.nets.empty()) {
      s_nextSetupRetry = now + kSetupRetryMs;
      return;
    }
    if (WiFi.softAPgetStationNum() == 0) {
      joinSaved(c);
      s_joining = true;
      s_joinStart = now;
    } else {
      s_nextSetupRetry = now + 15000;
    }
  }
}

static void loopRun(uint32_t now) {
  if (s_tryState == 1) return;
  if (staConnected()) {
    s_lostSince = 0;
    s_backoffMs = 1000;
    return;
  }
  if (s_lostSince == 0) {
    s_lostSince = now ? now : 1;
    s_nextReconnect = now + 500;
    s_backoffMs = 1000;
  }
  NetCfg c = loadCfg();
  if (c.nets.size() > 1 && (uint32_t)(now - s_lostSince) >= kRoamAfterMs) {
    if ((uint32_t)(now - s_lastConnTry) >= kJoinTimeoutMs) {
      staStop();
      s_cand = (s_cand + 1) % c.nets.size();
      joinSaved(c);
    }
  } else if ((int32_t)(now - s_nextReconnect) >= 0) {
    WiFi.reconnect();
    s_nextReconnect = now + s_backoffMs;
    s_backoffMs = std::min<uint32_t>(s_backoffMs * 2, 30000);
  }
  if ((uint32_t)(now - s_lostSince) >= kLostToSetupMs && !stateReceiveOnly()) {
    s_lostSince = 0;
    enterSetup(false);
  }
}

static void loopTry(uint32_t now) {
  bool pending = false;
  String ssid, pass;
  if (s_mtx && xSemaphoreTake(s_mtx, portMAX_DELAY)) {
    if (s_tryPending) {
      pending = true;
      s_tryPending = false;
      ssid = s_trySsid;
      pass = s_tryPass;
    }
    xSemaphoreGive(s_mtx);
  }
  if (pending) {
    beginJoin(ssid, pass);
    s_tryStart = now;
    s_tryActive = true;
    return;
  }
  if (!s_tryActive) return;
  String want;
  if (s_mtx && xSemaphoreTake(s_mtx, portMAX_DELAY)) {
    want = s_trySsid;
    xSemaphoreGive(s_mtx);
  }
  int result = 0;
  if (staConnected() && WiFi.SSID() == want) {
    result = 2;
  } else {
    nudgeJoin(now);
    if ((uint32_t)(now - s_tryStart) >= kJoinTimeoutMs) {
      xlog("wifi fail reason=%d", (int)s_lastReason);
      staStop();
      result = 3;
    }
  }
  if (result == 0) return;
  s_tryActive = false;
  if (result == 3) {
    // Fall back to the normal flow: rejoin the saved network.
    s_joining = false;
    s_lostSince = 0;
  }
  if (s_mtx && xSemaphoreTake(s_mtx, portMAX_DELAY)) {
    s_tryState = result;
    xSemaphoreGive(s_mtx);
  }
}

void netBegin() {
  if (!s_mtx) s_mtx = xSemaphoreCreateMutex();
  NetCfg c = loadCfg();
  WiFi.persistent(false);
  WiFi.onEvent(onWifiEvent);
  if (c.name.length() > 0) WiFi.setHostname(c.name.c_str());
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  WiFi.setSleep(false);
  s_lastInfo = 0;
  if (c.ssid.length() == 0 && !stateReceiveOnly()) {
    enterSetup(false);
  } else {
    enterConnecting();
  }
}

void netLoop() {
  uint32_t now = millis();

  if (s_reqExit) {
    s_reqExit = false;
    if (s_mode == Mode::Setup) enterConnecting();
  }
  uint8_t req = s_reqEnter;
  if (req) {
    s_reqEnter = 0;
    enterSetup(req == 2);
  }

  if (s_gotIpFlag) {
    s_gotIpFlag = false;
    serialLine(String("XRPT IP ") + WiFi.localIP().toString());
    refreshInfo(now, true);
  }

  loopTry(now);

  switch (s_mode) {
    case Mode::Connecting: loopConnecting(now); break;
    case Mode::Setup: loopSetup(now); break;
    case Mode::Run: loopRun(now); break;
  }

  refreshInfo(now, false);
}

void netEnterSetup(bool manual) { s_reqEnter = manual ? 2 : 1; }

void netExitSetup() { s_reqExit = true; }

bool netInSetup() { return s_mode == Mode::Setup; }

bool netSetupManual() { return s_mode == Mode::Setup && s_manual; }

void netNoteActivity() { s_lastActivity = millis(); }

void netTryCredentials(const String &ssid, const String &pass) {
  if (!s_mtx) s_mtx = xSemaphoreCreateMutex();
  xSemaphoreTake(s_mtx, portMAX_DELAY);
  s_trySsid = ssid;
  s_tryPass = pass;
  s_tryPending = true;
  s_tryState = 1;
  xSemaphoreGive(s_mtx);
}

int netTryStatus() {
  if (!s_mtx) return 0;
  int st;
  xSemaphoreTake(s_mtx, portMAX_DELAY);
  st = s_tryState;
  if (st == 2 || st == 3) s_tryState = 0;
  xSemaphoreGive(s_mtx);
  return st;
}

bool netScanStart() {
  if (!s_mtx) s_mtx = xSemaphoreCreateMutex();
  xSemaphoreTake(s_mtx, portMAX_DELAY);
  bool ok = true;
  if (!s_scanActive) {
    int16_t r = WiFi.scanNetworks(true);
    if (r == WIFI_SCAN_FAILED) {
      ok = false;
    } else {
      s_scanActive = true;
      s_scanReady = false;
    }
  }
  xSemaphoreGive(s_mtx);
  return ok;
}

struct ScanItem {
  String ssid;
  int rssi;
  bool secure;
};

static String buildScanJson(int n) {
  std::vector<ScanItem> items;
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (s.length() == 0) continue;
    int rssi = WiFi.RSSI(i);
    bool secure = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    bool found = false;
    for (auto &it : items) {
      if (it.ssid == s) {
        found = true;
        if (rssi > it.rssi) {
          it.rssi = rssi;
          it.secure = secure;
        }
        break;
      }
    }
    if (!found) items.push_back(ScanItem{s, rssi, secure});
  }
  std::sort(items.begin(), items.end(), [](const ScanItem &a, const ScanItem &b) { return a.rssi > b.rssi; });
  if (items.size() > 20) items.resize(20);
  JsonDocument d;
  JsonArray arr = d["networks"].to<JsonArray>();
  for (const auto &it : items) {
    JsonObject o = arr.add<JsonObject>();
    o["ssid"] = it.ssid;
    o["rssi"] = it.rssi;
    o["secure"] = it.secure;
  }
  String out;
  serializeJson(d, out);
  return out;
}

bool netScanPoll(String &resultJson) {
  if (!s_mtx) s_mtx = xSemaphoreCreateMutex();
  xSemaphoreTake(s_mtx, portMAX_DELAY);
  bool done = true;
  if (s_scanActive) {
    int16_t n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) {
      done = false;
    } else {
      if (n < 0) {
        s_scanJson = "{\"networks\":[]}";
      } else {
        s_scanJson = buildScanJson(n);
      }
      WiFi.scanDelete();
      s_scanActive = false;
      s_scanReady = true;
    }
  }
  if (done) {
    resultJson = s_scanReady ? s_scanJson : String("{\"networks\":[]}");
  }
  xSemaphoreGive(s_mtx);
  return done;
}

bool netTimeValid() { return time(nullptr) > 1700000000; }
