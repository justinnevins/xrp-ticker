#include "update_info.h"

#include <ArduinoJson.h>
#include <ctype.h>
#include <string.h>

namespace upd {
namespace {

const uint32_t kMaxImage = 0x330000;  // app slot size in default_8MB.csv
const size_t kMaxSig = 128;           // base64 of a P-256 DER signature is at most 96

// Reads "a.b.c" from the start of s. Returns the characters used, 0 on failure.
size_t triple(const std::string &s, uint32_t v[3]) {
  size_t i = 0;
  for (int part = 0; part < 3; part++) {
    size_t start = i;
    v[part] = 0;
    while (i < s.size() && isdigit((unsigned char)s[i]) && i - start < 6) v[part] = v[part] * 10 + (s[i++] - '0');
    if (i == start) return 0;
    if (part < 2) {
      if (i >= s.size() || s[i] != '.') return 0;
      i++;
    }
  }
  return i;
}

bool plainName(const std::string &s) {
  if (s.empty() || s.size() > 64 || s[0] == '.') return false;
  for (char c : s)
    if (!isalnum((unsigned char)c) && c != '.' && c != '-' && c != '_') return false;
  return true;
}

}  // namespace

bool parseVersionFile(const char *json, const char *board, Info &out) {
  JsonDocument d;
  if (!json || deserializeJson(d, json)) return false;
  JsonVariantConst b = d["boards"][board];
  Info i;
  i.version = d["version"] | "";
  i.file = b["file"] | "";
  i.sig = b["sig"] | "";
  i.size = b["size"] | 0u;
  uint32_t v[3];
  if (triple(i.version, v) != i.version.size() || i.version.empty()) return false;
  if (!plainName(i.file) || i.sig.empty() || i.sig.size() > kMaxSig) return false;
  if (i.size == 0 || i.size > kMaxImage) return false;
  out = i;
  return true;
}

bool isNewer(const std::string &latest, const std::string &current) {
  uint32_t a[3], b[3];
  if (latest.empty() || triple(latest, a) != latest.size()) return false;
  size_t n = triple(current, b);
  if (n == 0 || (n < current.size() && current[n] != '-')) return false;
  for (int i = 0; i < 3; i++)
    if (a[i] != b[i]) return a[i] > b[i];
  return false;
}

Verdict judge(const Health &h) {
  if (h.manualSetup) return Verdict::Keep;  // the button and the settings app work
  bool settled = h.upMs >= kSettleMs;
  if (h.receiveOnly) {
    if (settled && h.radioOk) return Verdict::Keep;
  } else if (!h.wifiConfigured) {
    if (settled) return Verdict::Keep;  // nothing to connect to yet
  } else if (h.priceShown || (settled && h.pairs == 0 && h.nodeConnected)) {
    return Verdict::Keep;
  }
  return h.upMs >= kTrialMs ? Verdict::GoBack : Verdict::Wait;
}

}  // namespace upd
