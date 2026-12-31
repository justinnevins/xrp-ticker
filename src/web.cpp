// HTTP server on port 80: settings app, /api/*, /update, captive probes, auth.
#include "web.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Update.h>
#include <WebServer.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <string.h>

#include "config_schema.h"
#include "config_store.h"
#include "currency.h"
#include "display_ui.h"
#include "jobs.h"
#include "crash.h"
#include "mesh.h"
#include "notify.h"
#include "net.h"
#include "state.h"
#include "updater.h"
#include "web_index_gz.h"

namespace {

const size_t kMaxConfigBody = 8192;
const char *kJson = "application/json";
const char *kPortalUrl = "http://192.168.4.1/";
const size_t kOtaHeadLen = 96;  // image header + app descriptor, checked before flashing

WebServer server(80);

// ---------------------------------------------------------------- helpers

void sendJson(int code, const String &body) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, kJson, body);
}

void sendMsg(int code, const char *msg) {
  JsonDocument d;
  d["ok"] = false;
  d["msg"] = msg;
  String s;
  serializeJson(d, s);
  sendJson(code, s);
}

void sendOk() { sendJson(200, "{\"ok\":true}"); }

// Single field validation failure: {"ok":false,"msg":...,"errors":[{"path":...,"msg":...}]}
void sendFieldError(const char *path, const char *msg) {
  JsonDocument d;
  d["ok"] = false;
  d["msg"] = msg;
  JsonObject e = d["errors"].add<JsonObject>();
  e["path"] = path;
  e["msg"] = msg;
  String s;
  serializeJson(d, s);
  sendJson(400, s);
}

String b64(const String &in) {
  static const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  String out;
  out.reserve(((in.length() + 2) / 3) * 4);
  size_t n = in.length();
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint8_t)in[i] << 16;
    if (i + 1 < n) v |= (uint8_t)in[i + 1] << 8;
    if (i + 2 < n) v |= (uint8_t)in[i + 2];
    out += tbl[(v >> 18) & 63];
    out += tbl[(v >> 12) & 63];
    out += (i + 1 < n) ? tbl[(v >> 6) & 63] : '=';
    out += (i + 2 < n) ? tbl[v & 63] : '=';
  }
  return out;
}

// Auth rule: when an admin password is set and Wi-Fi has been configured, every request
// that calls this needs "Authorization: Basic base64(admin:<pass>)".
bool authOk() {
  std::string pass;
  bool wifiSet;
  {
    StateGuard g;
    pass = g_cfg.adminPass;
    // A receive-only ticker is set up even without Wi-Fi, so the password still applies.
    wifiSet = !g_cfg.wifiSsid.empty() || stateReceiveOnly();
  }
  if (pass.empty() || !wifiSet) return true;
  String want = String("Basic ") + b64(String("admin:") + pass.c_str());
  String got = server.header("Authorization");
  if (got.length() != want.length()) return false;
  uint8_t diff = 0;
  for (size_t i = 0; i < want.length(); i++) diff |= (uint8_t)(want[i] ^ got[i]);
  return diff == 0;
}

// Returns true when the request may proceed. Replies 401 (no WWW-Authenticate) otherwise.
bool guard() {
  if (netInSetup()) netNoteActivity();
  if (authOk()) return true;
  sendMsg(401, "Password required");
  return false;
}

bool parseBody(JsonDocument &doc, int maxLen) {
  if (!server.hasArg("plain")) return false;
  const String &body = server.arg("plain");
  if ((int)body.length() > maxLen) return false;
  return !deserializeJson(doc, body);
}

// ---------------------------------------------------------------- handlers

void handleRoot() {
  if (netInSetup()) netNoteActivity();
  server.sendHeader("Content-Encoding", "gzip");
  server.sendHeader("Cache-Control", "no-cache");
  server.send_P(200, "text/html; charset=utf-8", (PGM_P)WEB_INDEX_GZ, WEB_INDEX_GZ_LEN);
}

void handleGetConfig() {
  if (!guard()) return;
  sendJson(200, configJsonMasked());
}

void handlePostConfig() {
  if (!guard()) return;
  if (server.clientContentLength() > (int)kMaxConfigBody ||
      (server.hasArg("plain") && server.arg("plain").length() > kMaxConfigBody)) {
    sendMsg(413, "Config is too large");
    return;
  }
  JsonDocument in;
  if (!parseBody(in, (int)kMaxConfigBody) || !in.is<JsonObject>()) {
    sendFieldError("", "Invalid JSON");
    return;
  }
  ApplyResult r = configApply(in.as<JsonVariantConst>());
  if (!r.ok) {
    String errs = cfgErrorsJson(r.errs).c_str();
    sendJson(400, String("{\"ok\":false,\"errors\":") + errs + "}");
    return;
  }
  JsonDocument out;
  out["ok"] = true;
  out["reboot"] = r.reboot;
  String s;
  serializeJson(out, s);
  sendJson(200, s);
  if (r.reboot) {
    scheduleReboot(1500);
  } else if (netInSetup() && netSetupManual()) {
    netExitSetup();
  }
}

void handleState() {
  if (!guard()) return;
  sendJson(200, stateJson());
}

void handleFrame() {
  if (!guard()) return;
  static uint8_t buf[1024];
  displayFrame(buf);
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "application/octet-stream", (PGM_P)buf, sizeof(buf));
}

void startJob(JobKind kind, JsonVariantConst args) {
  int id = jobStart(kind, args);
  if (id < 0) {
    sendMsg(429, "Busy, try again");
    return;
  }
  sendJson(202, String("{\"job\":") + id + "}");
}

void handleScan() {
  if (!guard()) return;
  JsonDocument none;
  startJob(JobKind::Scan, none.as<JsonVariantConst>());
}

void handleTestNode() {
  if (!guard()) return;
  JsonDocument in;
  if (!parseBody(in, 1024)) {
    sendFieldError("", "Invalid JSON");
    return;
  }
  const char *urlC = in["url"].is<const char *>() ? in["url"].as<const char *>() : "";
  std::string url = urlC;
  bool insecure = in["insecure"].is<bool>() ? in["insecure"].as<bool>() : false;
  static const char *kBadUrl = "Node must look like ws://host:port/ or wss://host:port/";
  NodeUrl nu;
  if (!parseNodeUrl(url, nu)) {
    sendFieldError("url", kBadUrl);
    return;
  }
  if (!nu.tls) {
    if (!isLocalHost(nu.host)) {
      sendFieldError("url", "Unencrypted ws:// is only allowed for nodes on your local network");
      return;
    }
    insecure = false;
  }
  JsonDocument args;
  args["url"] = url;
  args["insecure"] = insecure;
  startJob(JobKind::TestNode, args.as<JsonVariantConst>());
}

void handleTestPair() {
  if (!guard()) return;
  JsonDocument in;
  if (!parseBody(in, 1024)) {
    sendFieldError("", "Invalid JSON");
    return;
  }
  std::string cur = in["currency"].is<const char *>() ? in["currency"].as<const char *>() : "";
  std::string issuer = in["issuer"].is<const char *>() ? in["issuer"].as<const char *>() : "";
  std::string norm;
  if (!currency::normalize(cur, norm)) {
    sendFieldError("currency", "Currency must be a 3-character code, a 4-20 character name, or 40 hex characters");
    return;
  }
  if (!currency::isValidAddress(issuer)) {
    sendFieldError("issuer", "Issuer is not a valid XRPL address");
    return;
  }
  JsonDocument args;
  args["currency"] = norm;
  args["issuer"] = issuer;
  startJob(JobKind::TestPair, args.as<JsonVariantConst>());
}

void handleJob() {
  if (!guard()) return;
  if (!server.hasArg("id")) {
    sendMsg(404, "Unknown job");
    return;
  }
  int id = server.arg("id").toInt();
  bool done = false;
  String res;
  if (id <= 0 || !jobGet(id, done, res)) {
    sendMsg(404, "Unknown job");
    return;
  }
  if (!done) {
    sendJson(200, "{\"done\":false}");
    return;
  }
  if (res.length() == 0) res = "{}";
  sendJson(200, String("{\"done\":true,\"result\":") + res + "}");
}

void handleAction() {
  if (!guard()) return;
  JsonDocument in;
  if (!parseBody(in, 1024) || !in["do"].is<const char *>()) {
    sendMsg(400, "Unknown action");
    return;
  }
  String act = in["do"].as<const char *>();
  if (act == "next-view") {
    displayNextView();
  } else if (act == "next-pair") {
    displayNextPair();
  } else if (act == "reboot") {
    scheduleReboot(1500);
  } else if (act == "setup-mode") {
    netEnterSetup(true);
  } else if (act == "exit-setup") {
    if (netInSetup()) netExitSetup();
  } else if (act == "dismiss") {
    displayAlertDismiss();
  } else if (act == "test-payment") {
    notifyTest("payment");
  } else if (act == "test-price") {
    notifyTest("price");
  } else if (act == "clear-crash") {
    if (!crashClear()) {
      sendMsg(500, "Could not clear the crash report");
      return;
    }
  } else if (act == "mesh-test") {
    if (!meshTest()) {
      sendMsg(400, stateReceiveOnly() ? "This ticker only receives" : "Set up a Meshtastic channel first");
      return;
    }
  } else if (act == "check-update") {
    updaterCheck();
  } else if (act == "install-update") {
    if (!updaterInstall()) {
      sendMsg(409, "No update to install right now");
      return;
    }
  } else if (act == "factory-reset") {
    configErase();
    scheduleReboot(1500);
  } else {
    sendMsg(400, "Unknown action");
    return;
  }
  sendOk();
}

void handleBackup() {
  if (!guard()) return;
  String name;
  {
    StateGuard g;
    name = g_cfg.name.c_str();
  }
  server.sendHeader("Content-Disposition", String("attachment; filename=xrp-ticker-") + name + ".json");
  sendJson(200, configJsonMasked());
}

void handleCaptive() {
  if (netInSetup()) {
    netNoteActivity();
    server.sendHeader("Location", kPortalUrl, true);
    server.send(302, "text/plain", "");
  } else {
    server.send(404, "text/plain", "Not found");
  }
}

void handleNotFound() {
  if (netInSetup()) {
    netNoteActivity();
    server.sendHeader("Location", kPortalUrl, true);
    server.send(302, "text/plain", "");
    return;
  }
  server.send(404, "text/plain", "Not found");
}

// ---------------------------------------------------------------- OTA upload

struct Ota {
  bool failed = false;
  int code = 400;
  String msg;
  bool began = false;
  bool finished = false;
  size_t total = 0;
  size_t partSize = 0;
  uint8_t head[kOtaHeadLen];
  size_t headLen = 0;
};
Ota ota;

void otaFail(int code, const char *msg) {
  if (ota.failed) return;
  ota.failed = true;
  ota.code = code;
  ota.msg = msg;
  if (ota.began) {
    Update.abort();
    ota.began = false;
  }
}

bool otaImageOk(const uint8_t *h) {
  if (h[0] != 0xE9) return false;
  uint32_t magic = h[32] | (h[33] << 8) | (h[34] << 16) | ((uint32_t)h[35] << 24);
  if (magic != 0xABCD5432UL) return false;
  // esp_app_desc_t: magic(4) secure_version(4) reserv1(8) version(32) project_name(32)
  // Each board has its own project name, so an image for another board is refused.
  return strncmp((const char *)h + 80, XRPT_PROJECT_NAME, 32) == 0;
}

// Writes data to flash once the image header has passed the check.
void otaWrite(const uint8_t *data, size_t len) {
  if (len == 0 || ota.failed) return;
  if (Update.write((uint8_t *)data, len) != len) {
    otaFail(500, "Update failed");
  }
}

void otaFeed(const uint8_t *data, size_t len) {
  if (ota.failed || len == 0) return;
  ota.total += len;
  if (ota.partSize && ota.total > ota.partSize) {
    otaFail(400, "Image too large");
    return;
  }
  if (!ota.began) {
    size_t n = kOtaHeadLen - ota.headLen;
    if (n > len) n = len;
    memcpy(ota.head + ota.headLen, data, n);
    ota.headLen += n;
    data += n;
    len -= n;
    if (ota.headLen < kOtaHeadLen) return;
    if (!otaImageOk(ota.head)) {
      otaFail(400, "Not an XRP Ticker app image");
      return;
    }
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
      otaFail(500, "Update failed");
      return;
    }
    ota.began = true;
    otaWrite(ota.head, kOtaHeadLen);
  }
  otaWrite(data, len);
}

void handleUpload() {
  HTTPUpload &up = server.upload();
  switch (up.status) {
    case UPLOAD_FILE_START: {
      if (Update.isRunning() && !updaterBusy()) Update.abort();
      ota = Ota();
      if (netInSetup()) netNoteActivity();
      if (!authOk()) {
        otaFail(401, "Password required");
        return;
      }
      // The spare slot holds the version to go back to, or is being written right now.
      if (updaterOnTrial() || updaterBusy()) {
        otaFail(409, "Busy with an update, try again in a few minutes");
        return;
      }
      if (up.name != "firmware") {
        otaFail(400, "Not an XRP Ticker app image");
        return;
      }
      const esp_partition_t *p = esp_ota_get_next_update_partition(nullptr);
      if (!p) {
        otaFail(500, "Update failed");
        return;
      }
      ota.partSize = p->size;
      break;
    }
    case UPLOAD_FILE_WRITE:
      otaFeed(up.buf, up.currentSize);
      break;
    case UPLOAD_FILE_END:
      if (ota.failed) break;
      if (!ota.began) {
        otaFail(400, "Not an XRP Ticker app image");
        break;
      }
      if (!Update.end(true)) {
        otaFail(500, "Update failed");
        break;
      }
      ota.began = false;
      ota.finished = true;
      break;
    case UPLOAD_FILE_ABORTED:
      if (ota.began) Update.abort();
      ota.began = false;
      ota.failed = true;
      break;
  }
}

void handleUpdateDone() {
  if (!authOk()) {
    sendMsg(401, "Password required");
    return;
  }
  if (ota.failed) {
    sendMsg(ota.code, ota.msg.c_str());
  } else if (!ota.finished) {
    sendMsg(400, "Not an XRP Ticker app image");
  } else {
    sendOk();
    scheduleReboot(1500);
  }
  ota = Ota();
}

}  // namespace

void webBegin() {
  static const char *keys[] = {"Authorization"};
  server.collectHeaders(keys, 1);

  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/config", HTTP_GET, handleGetConfig);
  server.on("/api/config", HTTP_POST, handlePostConfig);
  server.on("/api/state", HTTP_GET, handleState);
  server.on("/api/frame", HTTP_GET, handleFrame);
  server.on("/api/scan", HTTP_POST, handleScan);
  server.on("/api/test-node", HTTP_POST, handleTestNode);
  server.on("/api/test-pair", HTTP_POST, handleTestPair);
  server.on("/api/job", HTTP_GET, handleJob);
  server.on("/api/action", HTTP_POST, handleAction);
  server.on("/api/backup", HTTP_GET, handleBackup);
  server.on("/update", HTTP_POST, handleUpdateDone, handleUpload);

  const char *probes[] = {"/generate_204", "/gen_204", "/hotspot-detect.html", "/connecttest.txt", "/ncsi.txt", "/fwlink"};
  for (const char *p : probes) server.on(p, HTTP_ANY, handleCaptive);
  server.onNotFound(handleNotFound);
  server.begin();
}

void webLoop() { server.handleClient(); }
