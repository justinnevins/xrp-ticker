// Device updates. The image is hashed while it is written to the spare app slot, and the
// slot is made bootable only when the signature matches the release key.
#include "updater.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <NetworkClient.h>
#include <NetworkClientSecure.h>
#include <Update.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mbedtls/base64.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <string.h>

#include <memory>
#include <new>

#include "board.h"
#include "certs.h"
#include "mesh.h"
#include "net.h"
#include "serial_cmd.h"
#include "state.h"
#include "update_info.h"
#include "update_key.h"
#include "xrpl_client.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif
#ifndef XRPT_UPDATE_BASE
#define XRPT_UPDATE_BASE "https://xrpticker.com/firmware/"
#endif
#ifdef XRPT_BOARD_V4
#define XRPT_UPDATE_BOARD "v4"
#else
#define XRPT_UPDATE_BOARD "v3"
#endif

// The Arduino core would otherwise confirm a new version before it has run at all.
extern "C" bool verifyRollbackLater() { return true; }

namespace {

const uint32_t kFirstCheckMs = 90 * 1000;
const uint32_t kCheckEveryMs = 24UL * 60 * 60 * 1000;
const uint32_t kRetryMs = 60UL * 60 * 1000;
const uint32_t kStallMs = 20000;
const int kMaxResumes = 10;  // a weak signal can drop the connection several times in one image
const size_t kMaxVersionFile = 4096;

enum class Step : uint8_t { Idle, Checking, Installing, Restarting, Failed };

// Guarded by the state mutex.
upd::Info s_found;
Step s_step = Step::Idle;
String s_error;
int s_percent = 0;
String s_backFrom;  // version that was installed and did not start properly

volatile bool s_onTrial = false;
uint32_t s_nextCheckMs = kFirstCheckMs;

const char *stepName(Step s) {
  switch (s) {
    case Step::Checking: return "checking";
    case Step::Installing: return "installing";
    case Step::Restarting: return "restarting";
    case Step::Failed: return "failed";
    default: return "idle";
  }
}

void setStep(Step step, const char *error = "") {
  StateGuard g;
  s_step = step;
  s_error = error;
}

// GET url over HTTPS with the pinned roots. A plain http:// base is for bench builds only:
// the signature is checked either way.
struct Get {
  NetworkClient plain;
  NetworkClientSecure tls;
  HTTPClient http;
  int open(const String &url, size_t from = 0) {
    http.setConnectTimeout(10000);
    http.setTimeout(10000);
    bool ok;
    if (url.startsWith("https://")) {
      tls.setCACert(XRPT_CA_BUNDLE);
      ok = http.begin(tls, url);
    } else {
      ok = http.begin(plain, url);
    }
    if (!ok) return -1;
    if (from) http.addHeader("Range", String("bytes=") + (unsigned)from + "-");
    return http.GET();
  }
  ~Get() { http.end(); }
};

bool fetchInfo(upd::Info &info) {
  Get get;
  if (get.open(String(XRPT_UPDATE_BASE) + "update.json") != HTTP_CODE_OK) return false;
  int len = get.http.getSize();
  if (len > (int)kMaxVersionFile) return false;
  String body = get.http.getString();
  return body.length() <= kMaxVersionFile && upd::parseVersionFile(body.c_str(), XRPT_UPDATE_BOARD, info);
}

bool signatureOk(const uint8_t hash[32], const std::string &sigB64) {
  uint8_t sig[96];
  size_t sigLen = 0;
  if (mbedtls_base64_decode(sig, sizeof(sig), &sigLen, (const uint8_t *)sigB64.data(), sigB64.size()) != 0) return false;
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  bool ok = mbedtls_pk_parse_public_key(&pk, (const uint8_t *)XRPT_UPDATE_KEY, sizeof(XRPT_UPDATE_KEY)) == 0 &&
            mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, 32, sig, sigLen) == 0;
  mbedtls_pk_free(&pk);
  return ok;
}

// The image must be for this board and carry the version the file promised. Without this a
// validly signed old image could be offered as a new one.
bool headerOk(const uint8_t *h, const std::string &version) {
  uint32_t magic = h[32] | (h[33] << 8) | (h[34] << 16) | ((uint32_t)h[35] << 24);
  return h[0] == 0xE9 && magic == 0xABCD5432UL && strncmp((const char *)h + 48, version.c_str(), 32) == 0 &&
         strncmp((const char *)h + 80, XRPT_PROJECT_NAME, 32) == 0;
}

// Asks for the image from byte `from` on. False unless the server sends exactly the rest of it.
bool openImage(std::unique_ptr<Get> &get, const upd::Info &info, size_t from) {
  get.reset();  // free the old connection before making another: TLS needs the memory
  get.reset(new (std::nothrow) Get());
  if (!get) return false;
  int code = get->open(String(XRPT_UPDATE_BASE) + info.file.c_str(), from);
  return code == (from ? HTTP_CODE_PARTIAL_CONTENT : HTTP_CODE_OK) && get->http.getSize() == (int)(info.size - from);
}

// Returns nullptr on success, else what to tell the user.
const char *download(const upd::Info &info) {
  std::unique_ptr<Get> get;
  if (!openImage(get, info, 0)) return "Could not download the update";
  NetworkClient *in = get->http.getStreamPtr();
  if (!Update.begin(info.size, U_FLASH)) return "Could not start writing the update";

  static uint8_t buf[4096];
  uint8_t head[96];
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  const char *err = nullptr;
  size_t done = 0;
  uint32_t lastData = millis();
  int resumes = 0;
  while (done < info.size && !err) {
    size_t want = info.size - done;
    if (want > sizeof(buf)) want = sizeof(buf);
    int n = in->available() ? in->read(buf, want) : 0;
    if (n <= 0) {
      if (in && in->connected() && millis() - lastData <= kStallMs) {
        vTaskDelay(pdMS_TO_TICKS(10));
        continue;
      }
      // Pick up where it stopped. What is written and hashed so far stays.
      in = nullptr;
      while (!in && resumes < kMaxResumes) {
        resumes++;
        xlog("update resume %d at %u", resumes, (unsigned)done);
        vTaskDelay(pdMS_TO_TICKS(2000));
        if (openImage(get, info, done)) in = get->http.getStreamPtr();
      }
      if (!in) err = "The download stopped";
      lastData = millis();
      continue;
    }
    lastData = millis();
    // BENCH BUILD ONLY: drop the connection every 300 kB.
    static size_t cutAt = 300000;
    if (done == 0) cutAt = 300000;
    if (!strcmp(FW_VERSION, "2.9.99") && done >= cutAt) {
      cutAt += 300000;
      xlog("bench: dropping at %u", (unsigned)done);
      in->stop();
    }
    if (done < sizeof(head)) {
      size_t c = sizeof(head) - done < (size_t)n ? sizeof(head) - done : (size_t)n;
      memcpy(head + done, buf, c);
      if (done + c == sizeof(head) && !headerOk(head, info.version)) err = "The update is not for this ticker";
    }
    mbedtls_sha256_update(&sha, buf, n);
    if (!err && Update.write(buf, n) != (size_t)n) err = "Could not write the update";
    done += n;
    StateGuard g;
    s_percent = (int)(done * 100ULL / info.size);
  }
  uint8_t hash[32];
  mbedtls_sha256_finish(&sha, hash);
  mbedtls_sha256_free(&sha);
  if (!err && !signatureOk(hash, info.sig)) err = "The update is not signed by XRP Ticker";
  if (!err && !Update.end()) err = "Could not finish the update";
  if (err) Update.abort();
  return err;
}

void checkTask(void *) {
  upd::Info info;
  xrplPause(true);  // room for a second secure connection
  bool ok = fetchInfo(info);
  xrplPause(false);
  {
    StateGuard g;
    if (ok) s_found = info;
    s_step = Step::Idle;
    s_error = ok ? "" : "Could not check for updates";
    s_nextCheckMs = millis() + (ok ? kCheckEveryMs : kRetryMs);
  }
  // The largest free block matters: verifying a certificate needs memory in one piece.
  xlog("update check %s %s heap=%u block=%u", ok ? "ok" : "failed", ok ? info.version.c_str() : "",
       (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
  vTaskDelete(nullptr);
}

void installTask(void *) {
  upd::Info info;
  {
    StateGuard g;
    info = s_found;
  }
  xrplPause(true);
  const char *err = download(info);
  if (err) {
    xrplPause(false);  // on success it stays closed until the restart
    setStep(Step::Failed, err);
    xlog("update failed: %s", err);
  } else {
    setStep(Step::Restarting);
    xlog("update %s installed", info.version.c_str());
    scheduleReboot(1500);
  }
  vTaskDelete(nullptr);
}

bool start(Step step, TaskFunction_t fn) {
  StateGuard g;
  if (s_step != Step::Idle && s_step != Step::Failed) return false;
  s_step = step;
  s_error = "";
  s_percent = 0;
  if (xTaskCreatePinnedToCore(fn, "update", 12288, nullptr, 1, nullptr, 1) == pdPASS) return true;
  s_step = Step::Failed;
  s_error = "Not enough memory";
  return false;
}

void keep() {
  if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
    s_onTrial = false;
    xlog("update kept");
  }
}

void judgeTrial() {
  upd::Health h;
  h.upMs = millis();
  h.manualSetup = netSetupManual();
  h.radioOk = meshRxInfo().ok;
  {
    StateGuard g;
    h.wifiConfigured = !g_cfg.wifiSsid.empty();
    h.receiveOnly = stateReceiveOnly();
    h.nodeConnected = g_state.nodeConnected;
    h.pairs = statePairCount();
    for (int i = 0; i < h.pairs; i++)
      if (g_state.pairs[i].updatedMs) h.priceShown = true;
  }
  switch (upd::judge(h)) {
    case upd::Verdict::Keep: keep(); break;
    case upd::Verdict::GoBack:
      xlog("update did not work, going back");
      delay(200);
      esp_ota_mark_app_invalid_rollback_and_reboot();  // returns only if there is nothing to go back to
      keep();
      break;
    default: break;
  }
}

}  // namespace

void updaterBegin() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t state;
  s_onTrial = running && esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
  const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
  esp_app_desc_t desc;
  if (bad && esp_ota_get_partition_description(bad, &desc) == ESP_OK) {
    desc.version[sizeof(desc.version) - 1] = 0;
    s_backFrom = desc.version;
  }
}

void updaterLoop() {
  static uint32_t lastJudge = 0;
  if (s_onTrial) {
    if (millis() - lastJudge >= 1000) {
      lastJudge = millis();
      judgeTrial();
    }
    return;  // the spare slot holds the version to go back to: do not overwrite it
  }
  bool due;
  {
    StateGuard g;
    due = (int32_t)(millis() - s_nextCheckMs) >= 0;
  }
  // The certificate check needs the clock.
  if (due && WiFi.status() == WL_CONNECTED && netTimeValid()) updaterCheck();
}

void updaterCheck() {
  if (!s_onTrial) start(Step::Checking, checkTask);
}

bool updaterInstall() {
  if (s_onTrial) return false;
  {
    StateGuard g;
    if (!upd::isNewer(s_found.version, FW_VERSION)) return false;
  }
  return start(Step::Installing, installTask);
}

bool updaterBusy() {
  StateGuard g;
  return s_step == Step::Checking || s_step == Step::Installing || s_step == Step::Restarting;
}

bool updaterOnTrial() { return s_onTrial; }

void updaterBeforeRestart() {
  if (s_onTrial) keep();
}

void updaterStateJson(JsonObject o) {
  StateGuard g;
  o["latest"] = String(s_found.version.c_str());
  o["available"] = upd::isNewer(s_found.version, FW_VERSION);
  o["step"] = stepName(s_step);
  o["percent"] = s_percent;
  o["error"] = s_error;
  o["trial"] = (bool)s_onTrial;
  o["went_back_from"] = s_backFrom;
}
