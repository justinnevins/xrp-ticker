// Improv Serial v1: provisioning of Wi-Fi credentials over the USB serial port.
#include "improv.h"

#include <ArduinoJson.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <vector>

#include "config_store.h"
#include "net.h"
#include "serial_cmd.h"
#include "state.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif

namespace {

const uint8_t kVersion = 1;
const size_t kHeaderLen = 9;  // "IMPROV", version, type, length

enum PacketType : uint8_t { kTypeCurrentState = 0x01, kTypeErrorState = 0x02, kTypeRpc = 0x03, kTypeRpcResult = 0x04 };
enum State : uint8_t { kStateReady = 0x02, kStateProvisioning = 0x03, kStateProvisioned = 0x04 };
enum Cmd : uint8_t { kCmdWifiSettings = 0x01, kCmdGetState = 0x02, kCmdGetInfo = 0x03, kCmdGetNetworks = 0x04 };
enum Err : uint8_t { kErrNone = 0x00, kErrInvalidRpc = 0x01, kErrUnknownRpc = 0x02, kErrUnableToConnect = 0x03 };

SemaphoreHandle_t s_mtx = nullptr;
bool s_provisioning = false;
String s_ssid, s_pass;
bool s_wantNetworks = false;
bool s_scanStarted = false;

void lock() {
  if (!s_mtx) s_mtx = xSemaphoreCreateRecursiveMutex();
  xSemaphoreTakeRecursive(s_mtx, portMAX_DELAY);
}
void unlock() { xSemaphoreGiveRecursive(s_mtx); }

struct Lock {
  Lock() { lock(); }
  ~Lock() { unlock(); }
};

void sendPacket(uint8_t type, const uint8_t *data, size_t len) {
  if (len > 255) return;
  uint8_t buf[kHeaderLen + 255 + 1];
  memcpy(buf, "IMPROV", 6);
  buf[6] = kVersion;
  buf[7] = type;
  buf[8] = (uint8_t)len;
  if (len) memcpy(buf + kHeaderLen, data, len);
  uint8_t sum = 0;
  for (size_t i = 0; i < kHeaderLen + len; i++) sum += buf[i];
  buf[kHeaderLen + len] = sum;
  serialWrite(buf, kHeaderLen + len + 1);
}

void sendState(uint8_t st) { sendPacket(kTypeCurrentState, &st, 1); }
void sendError(uint8_t err) { sendPacket(kTypeErrorState, &err, 1); }

// RPC result: command, total length of the strings, then each string as length + bytes.
void sendRpcResult(uint8_t cmd, const std::vector<String> &strings) {
  uint8_t data[256];
  size_t n = 0;
  data[n++] = cmd;
  data[n++] = 0;  // total length, filled in below
  for (const String &s : strings) {
    size_t sl = s.length();
    if (sl > 255) sl = 255;
    if (n + 1 + sl > sizeof(data)) break;
    data[n++] = (uint8_t)sl;
    memcpy(data + n, s.c_str(), sl);
    n += sl;
  }
  data[1] = (uint8_t)(n - 2);
  sendPacket(kTypeRpcResult, data, n);
}

bool isProvisioned() {
  StateGuard g;
  return g_state.mode == Mode::Run && g_state.ip.length() > 0;
}

String deviceUrl() { return String("http://") + WiFi.localIP().toString() + "/"; }

uint8_t currentState() {
  {
    Lock l;
    if (s_provisioning) return kStateProvisioning;
  }
  return (isProvisioned() && WiFi.status() == WL_CONNECTED) ? kStateProvisioned : kStateReady;
}

// Reads a length-prefixed string at data[pos]; advances pos.
bool readString(const uint8_t *data, size_t len, size_t &pos, String &out) {
  if (pos >= len) return false;
  size_t sl = data[pos++];
  if (pos + sl > len) return false;
  out = "";
  out.reserve(sl);
  for (size_t i = 0; i < sl; i++) out += (char)data[pos + i];
  pos += sl;
  return true;
}

void handleWifiSettings(const uint8_t *data, size_t len) {
  size_t pos = 0;
  String ssid, pass;
  if (!readString(data, len, pos, ssid) || !readString(data, len, pos, pass) || ssid.length() == 0) {
    sendError(kErrInvalidRpc);
    return;
  }
  {
    Lock l;
    if (s_provisioning) {
      sendError(kErrInvalidRpc);
      return;
    }
    s_provisioning = true;
    s_ssid = ssid;
    s_pass = pass;
  }
  sendState(kStateProvisioning);
  netTryCredentials(ssid, pass);
}

void handleGetInfo() {
  String name;
  {
    StateGuard g;
    name = g_cfg.name.c_str();
  }
  sendRpcResult(kCmdGetInfo, {String("XRP Ticker"), String(FW_VERSION), String("ESP32-S3"), name});
}

void handleRpc(const uint8_t *data, size_t len) {
  if (len < 2) {
    sendError(kErrInvalidRpc);
    return;
  }
  uint8_t cmd = data[0];
  size_t dlen = data[1];
  if (2 + dlen > len) {
    sendError(kErrInvalidRpc);
    return;
  }
  const uint8_t *args = data + 2;
  switch (cmd) {
    case kCmdWifiSettings: handleWifiSettings(args, dlen); break;
    case kCmdGetState: {
      uint8_t st = currentState();
      sendState(st);
      if (st == kStateProvisioned) sendRpcResult(kCmdGetState, {deviceUrl()});
      break;
    }
    case kCmdGetInfo: handleGetInfo(); break;
    case kCmdGetNetworks: {
      Lock l;
      s_wantNetworks = true;
      s_scanStarted = netScanStart();
      break;
    }
    default: sendError(kErrUnknownRpc); break;
  }
}

void finishProvisioning(bool ok) {
  String ssid, pass;
  {
    Lock l;
    ssid = s_ssid;
    pass = s_pass;
    s_ssid = "";
    s_pass = "";
  }
  bool saved = false;
  if (ok) {
    JsonDocument doc;
    {
      StateGuard g;
      cfgAddNetworkPatch(g_cfgDoc.as<JsonVariantConst>(), ssid.c_str(), pass.c_str(), doc);
    }
    ApplyResult r = configApply(doc.as<JsonVariantConst>());
    saved = r.ok;
  }
  if (saved) {
    if (netInSetup()) netExitSetup();
    sendState(kStateProvisioned);
    sendRpcResult(kCmdWifiSettings, {deviceUrl()});
  } else {
    sendError(kErrUnableToConnect);
    sendState(kStateReady);
  }
  Lock l;
  s_provisioning = false;
}

void sendNetworks() {
  String json;
  JsonDocument doc;
  if (s_scanStarted) {
    if (!netScanPoll(json)) return;
    deserializeJson(doc, json);
  }
  {
    Lock l;
    s_wantNetworks = false;
    s_scanStarted = false;
  }
  JsonArrayConst nets = doc["networks"].as<JsonArrayConst>();
  for (JsonObjectConst n : nets) {
    sendRpcResult(kCmdGetNetworks,
                  {String(n["ssid"].as<const char *>()), String(n["rssi"].as<int>()), String(n["secure"].as<bool>() ? "YES" : "NO")});
  }
  sendRpcResult(kCmdGetNetworks, {});
}

}  // namespace

size_t improvPacketLength(const uint8_t *buf, size_t have) {
  if (have < kHeaderLen) return 0;
  return kHeaderLen + buf[8] + 1;
}

bool improvHandlePacket(const uint8_t *pkt, size_t len) {
  if (len < kHeaderLen + 1 || memcmp(pkt, "IMPROV", 6) != 0 || pkt[6] != kVersion) return false;
  size_t total = kHeaderLen + pkt[8] + 1;
  if (len != total) return false;
  uint8_t sum = 0;
  for (size_t i = 0; i + 1 < len; i++) sum += pkt[i];
  if (sum != pkt[len - 1]) {
    sendError(kErrInvalidRpc);
    return false;
  }
  if (pkt[7] == kTypeRpc) handleRpc(pkt + kHeaderLen, pkt[8]);
  return true;
}

void improvLoop() {
  bool prov, nets;
  {
    Lock l;
    prov = s_provisioning;
    nets = s_wantNetworks;
  }
  if (prov) {
    int st = netTryStatus();
    if (st == 2) {
      finishProvisioning(true);
    } else if (st == 3) {
      finishProvisioning(false);
    }
  }
  if (nets) sendNetworks();
}
