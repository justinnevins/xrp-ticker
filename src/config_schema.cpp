#include "config_schema.h"

#include <cmath>
#include <cstring>

#include "currency.h"
#include "mesh_proto.h"

static const char *kDefaults = R"JSON({
  "v": 1,
  "wifi": { "ssid": "", "pass": "", "more": [] },
  "device": { "name": "xrp-ticker", "admin_pass": "" },
  "nodes": [
    { "url": "wss://xrplcluster.com:443/", "insecure": false },
    { "url": "wss://s2.ripple.com:443/", "insecure": false }
  ],
  "pairs": [
    { "label": "XRP/USD", "currency": "USD",
      "issuer": "rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B", "symbol": "$", "decimals": 4,
      "above": 0, "below": 0, "flip": false }
  ],
  "price_source": "auto",
  "rotate_s": 0,
  "min_refresh_s": 4,
  "views": ["ticker", "chart", "portfolio", "network"],
  "wallets": [],
  "alerts": { "pct": 2.0, "window_min": 5, "flash_s": 3, "timeout_s": 0, "led": true },
  "payments": { "address": "", "min_xrp": 0.1, "timeout_s": 0, "led": true },
  "mesh": { "url": "", "role": "send", "every_min": 15, "payments": true, "data_min": 0 },
  "display": {
    "brightness": 255, "flip": true, "shift": true, "tz": "UTC0", "sparkline": true,
    "night": { "on": false, "start": "22:00", "end": "07:00", "brightness": 16 }
  }
})JSON";

static const char *kViewNames[] = {"ticker", "chart", "portfolio", "network", "logo"};
static const int kViewCount = sizeof(kViewNames) / sizeof(kViewNames[0]);

static const char *M_TIMEOUT = "Close after must be 0 (wait for the button) to 3600 seconds";
static const char *M_NODE = "Node must look like ws://host:port/ or wss://host:port/";
static const char *M_WS_LOCAL = "Unencrypted ws:// is only allowed for nodes on your local network";

void cfgDefaults(JsonDocument &d) {
  d.clear();
  deserializeJson(d, kDefaults);
}

// ---------- merge ----------

static bool isSecretPath(const std::string &path) {
  return path == "wifi.pass" || path == "device.admin_pass" || path == "mesh.url";
}

static void sanitizeArray(const char *key, JsonVariantConst src, JsonVariant dst) {
  // Replaces dst with a copy of src, keeping only known keys inside items.
  if (!src.is<JsonArrayConst>()) {
    dst.set(src);
    return;
  }
  JsonArray out = dst.to<JsonArray>();
  for (JsonVariantConst item : src.as<JsonArrayConst>()) {
    if (strcmp(key, "nodes") == 0 && item.is<JsonObjectConst>()) {
      JsonObject o = out.add<JsonObject>();
      if (!item["url"].isNull()) o["url"] = item["url"];
      o["insecure"] = item["insecure"].isNull() ? JsonVariantConst() : item["insecure"];
      if (item["insecure"].isNull()) o["insecure"] = false;
    } else if (strcmp(key, "pairs") == 0 && item.is<JsonObjectConst>()) {
      JsonObject o = out.add<JsonObject>();
      for (const char *k : {"label", "currency", "issuer", "symbol", "decimals", "above", "below", "flip"})
        if (!item[k].isNull()) o[k] = item[k];
      if (o["symbol"].isNull()) o["symbol"] = "";
      if (o["decimals"].isNull()) o["decimals"] = 4;
      if (o["above"].isNull()) o["above"] = 0;
      if (o["below"].isNull()) o["below"] = 0;
      if (o["flip"].isNull()) o["flip"] = false;
    } else if (strcmp(key, "more") == 0 && item.is<JsonObjectConst>()) {
      JsonObject o = out.add<JsonObject>();
      o["ssid"] = item["ssid"] | "";
      o["pass"] = item["pass"] | "";
    } else {
      out.add(item);
    }
  }
}

static void mergeInto(JsonVariant dst, JsonVariantConst src, JsonVariantConst schema, JsonVariantConst stored,
                      const std::string &prefix) {
  for (JsonPairConst kv : schema.as<JsonObjectConst>()) {
    const char *key = kv.key().c_str();
    JsonVariantConst in = src[key];
    if (in.isNull()) continue;
    std::string path = prefix.empty() ? key : prefix + "." + key;
    JsonVariantConst sch = kv.value();
    if (sch.is<JsonObjectConst>()) {
      if (in.is<JsonObjectConst>()) {
        if (!dst[key].is<JsonObject>()) dst[key].to<JsonObject>();
        mergeInto(dst[key], in, sch, stored[key], path);
      } else {
        dst[key] = in;  // wrong type; validation reports it
      }
    } else if (sch.is<JsonArrayConst>()) {
      sanitizeArray(key, in, dst[key]);
    } else if (path == "wifi.pass" && in.is<const char *>() && strcmp(in.as<const char *>(), CFG_SECRET_MASK) == 0) {
      dst[key] = in;  // resolved by network name once the whole config is merged
    } else if (isSecretPath(path) && in.is<const char *>() && strcmp(in.as<const char *>(), CFG_SECRET_MASK) == 0) {
      JsonVariantConst st = stored[key];
      const char *old = st.is<const char *>() ? st.as<const char *>() : "";
      dst[key] = strcmp(old, CFG_SECRET_MASK) == 0 ? "" : old;
    } else {
      dst[key] = in;
    }
  }
}

// The saved password for a network name, or nullptr.
static const char *storedPass(JsonVariantConst wifi, const char *ssid) {
  if (!*ssid) return nullptr;
  if (strcmp(wifi["ssid"] | "", ssid) == 0) return wifi["pass"] | "";
  for (JsonVariantConst n : wifi["more"].as<JsonArrayConst>())
    if (strcmp(n["ssid"] | "", ssid) == 0) return n["pass"] | "";
  return nullptr;
}

static bool isMask(JsonVariantConst v) { return v.is<const char *>() && strcmp(v.as<const char *>(), CFG_SECRET_MASK) == 0; }

// Turns masked passwords back into saved ones (by network name, because the list can be
// reordered), drops blank and repeated entries, and fills an empty first network.
static void tidyWifi(JsonDocument &work, JsonVariantConst stored) {
  JsonVariantConst old = stored["wifi"];
  JsonVariant wifi = work["wifi"];
  if (isMask(wifi["pass"])) {
    const char *p = storedPass(old, wifi["ssid"] | "");
    // An unknown name keeps the first network's password, as before.
    if (!p) p = old["pass"] | "";
    wifi["pass"] = isMask(old["pass"]) && strcmp(p, CFG_SECRET_MASK) == 0 ? "" : p;
  }
  if (!wifi["more"].is<JsonArray>()) return;  // wrong type; validation reports it
  JsonDocument kept;
  JsonArray out = kept.to<JsonArray>();
  for (JsonVariant n : wifi["more"].as<JsonArray>()) {
    if (!n.is<JsonObject>()) {
      out.add(n);
      continue;
    }
    const char *ssid = n["ssid"] | "";
    bool repeat = !*ssid || strcmp(wifi["ssid"] | "", ssid) == 0;
    for (JsonVariantConst k : out) repeat = repeat || strcmp(k["ssid"] | "", ssid) == 0;
    if (repeat) continue;
    if (isMask(n["pass"])) {
      const char *p = storedPass(old, ssid);
      n["pass"] = p ? p : "";
    }
    out.add(n);
  }
  if (!*(wifi["ssid"] | "") && out.size() > 0) {
    wifi["ssid"] = out[0]["ssid"];
    wifi["pass"] = out[0]["pass"];
    out.remove(0);
  }
  wifi["more"] = out;
}

void cfgAddNetworkPatch(JsonVariantConst stored, const char *ssid, const char *pass, JsonDocument &patch) {
  patch.clear();
  JsonObject wifi = patch["wifi"].to<JsonObject>();
  wifi["ssid"] = ssid;
  wifi["pass"] = pass;
  JsonArray more = wifi["more"].to<JsonArray>();
  auto keep = [&](const char *s, const char *p) {
    if (!*s || strcmp(s, ssid) == 0 || more.size() >= CFG_MAX_MORE_WIFI) return;
    JsonObject o = more.add<JsonObject>();
    o["ssid"] = s;
    o["pass"] = p;
  };
  keep(stored["wifi"]["ssid"] | "", stored["wifi"]["pass"] | "");
  for (JsonVariantConst n : stored["wifi"]["more"].as<JsonArrayConst>()) keep(n["ssid"] | "", n["pass"] | "");
}

bool cfgMerge(JsonVariantConst stored, JsonVariantConst incoming, JsonDocument &out, std::vector<CfgError> &errs) {
  errs.clear();
  if (!incoming.is<JsonObjectConst>()) {
    errs.push_back({"", "Config must be a JSON object"});
    return false;
  }
  JsonDocument schema;
  cfgDefaults(schema);
  JsonDocument work;
  cfgDefaults(work);
  if (stored.is<JsonObjectConst>()) mergeInto(work.as<JsonVariant>(), stored, schema.as<JsonVariantConst>(), JsonVariantConst(), "");
  mergeInto(work.as<JsonVariant>(), incoming, schema.as<JsonVariantConst>(), stored, "");
  tidyWifi(work, stored);
  if (!cfgValidate(work, errs)) return false;
  out.set(work);
  return true;
}

// ---------- validation ----------

static size_t utf8Len(const char *s) {
  size_t n = 0;
  for (; *s; s++)
    if (((unsigned char)*s & 0xC0) != 0x80) n++;
  return n;
}

static bool isIntIn(JsonVariantConst v, long lo, long hi) {
  if (!v.is<long>() && !v.is<double>()) return false;
  double d = v.as<double>();
  if (std::floor(d) != d) return false;
  return d >= lo && d <= hi;
}

static bool isIPv4(const std::string &h, int oct[4]) {
  int n = 0, val = -1;
  for (size_t i = 0; i <= h.size(); i++) {
    char c = i < h.size() ? h[i] : '.';
    if (c >= '0' && c <= '9') {
      val = (val < 0 ? 0 : val * 10) + (c - '0');
      if (val > 255) return false;
    } else if (c == '.') {
      if (val < 0 || n >= 4) return false;
      oct[n++] = val;
      val = -1;
    } else {
      return false;
    }
  }
  return n == 4;
}

static bool isHostName(const std::string &h) {
  if (h.empty() || h.size() > 253 || h.front() == '.' || h.back() == '.' || h.front() == '-') return false;
  for (char c : h)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.'))
      return false;
  return h.find("..") == std::string::npos;
}

bool parseNodeUrl(const std::string &url, NodeUrl &out) {
  std::string rest;
  if (url.compare(0, 5, "ws://") == 0) {
    out.tls = false;
    rest = url.substr(5);
  } else if (url.compare(0, 6, "wss://") == 0) {
    out.tls = true;
    rest = url.substr(6);
  } else {
    return false;
  }
  size_t slash = rest.find('/');
  std::string hp = slash == std::string::npos ? rest : rest.substr(0, slash);
  out.path = slash == std::string::npos ? "/" : rest.substr(slash);
  for (char c : out.path)
    if ((unsigned char)c <= 0x20 || (unsigned char)c > 0x7e) return false;
  size_t colon = hp.find(':');
  out.host = colon == std::string::npos ? hp : hp.substr(0, colon);
  out.port = out.tls ? 443 : 80;
  if (colon != std::string::npos) {
    std::string ps = hp.substr(colon + 1);
    if (ps.empty() || ps.size() > 5) return false;
    long p = 0;
    for (char c : ps) {
      if (c < '0' || c > '9') return false;
      p = p * 10 + (c - '0');
    }
    if (p < 1 || p > 65535) return false;
    out.port = (uint16_t)p;
  }
  int oct[4];
  bool allDigitsDots = !out.host.empty();
  for (char c : out.host)
    if (!((c >= '0' && c <= '9') || c == '.')) allDigitsDots = false;
  if (allDigitsDots) return isIPv4(out.host, oct);
  return isHostName(out.host);
}

bool isLocalHost(const std::string &host) {
  int o[4];
  if (isIPv4(host, o)) {
    return o[0] == 10 || (o[0] == 172 && o[1] >= 16 && o[1] <= 31) || (o[0] == 192 && o[1] == 168);
  }
  std::string h = host;
  for (auto &c : h) c = (char)tolower((unsigned char)c);
  if (h.size() > 6 && h.compare(h.size() - 6, 6, ".local") == 0) return true;
  return !h.empty() && h.find('.') == std::string::npos;
}

static const char *M_LEVEL = "Level must be 0 (off) or a positive price";

static bool isNumber(JsonVariantConst v) { return v.is<double>() || v.is<long>(); }

static bool isLevel(JsonVariantConst v) {
  if (!isNumber(v)) return false;
  double d = v.as<double>();
  return std::isfinite(d) && d >= 0 && d < 1e12;
}

static bool isHHMM(JsonVariantConst v) {
  if (!v.is<const char *>()) return false;
  const char *s = v.as<const char *>();
  if (strlen(s) != 5 || s[2] != ':') return false;
  for (int i : {0, 1, 3, 4})
    if (s[i] < '0' || s[i] > '9') return false;
  int hh = (s[0] - '0') * 10 + (s[1] - '0'), mm = (s[3] - '0') * 10 + (s[4] - '0');
  return hh < 24 && mm < 60;
}

static bool isPosixTz(JsonVariantConst v) {
  if (!v.is<const char *>()) return false;
  const char *s = v.as<const char *>();
  size_t n = strlen(s);
  if (n < 1 || n > 48) return false;
  if (!((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z') || s[0] == '<')) return false;
  for (size_t i = 0; i < n; i++)
    if ((unsigned char)s[i] < 0x21 || (unsigned char)s[i] > 0x7e) return false;
  return true;
}

static bool isDeviceName(JsonVariantConst v) {
  if (!v.is<const char *>()) return false;
  const char *s = v.as<const char *>();
  size_t n = strlen(s);
  if (n < 1 || n > 24 || s[0] == '-' || s[n - 1] == '-') return false;
  for (size_t i = 0; i < n; i++)
    if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-')) return false;
  return true;
}

static bool strLenIn(JsonVariantConst v, size_t lo, size_t hi, bool chars = false) {
  if (!v.is<const char *>()) return false;
  size_t n = chars ? utf8Len(v.as<const char *>()) : strlen(v.as<const char *>());
  return n >= lo && n <= hi;
}

bool cfgValidate(JsonDocument &d, std::vector<CfgError> &errs) {
  errs.clear();
  auto err = [&](const std::string &p, const char *m) { errs.push_back({p, m}); };

  if (!isIntIn(d["v"], CFG_VERSION, CFG_VERSION)) err("v", "Unsupported config version");

  if (!strLenIn(d["wifi"]["ssid"], 0, 32)) err("wifi.ssid", "Wi-Fi name is too long");
  {
    JsonVariantConst p = d["wifi"]["pass"];
    if (!p.is<const char *>() || !(strlen(p.as<const char *>()) == 0 || strLenIn(p, 8, 63)))
      err("wifi.pass", "Wi-Fi password must be 8 to 63 characters");
  }
  {
    JsonVariantConst more = d["wifi"]["more"];
    if (!more.is<JsonArrayConst>() || more.size() > CFG_MAX_MORE_WIFI) {
      err("wifi.more", "Save up to 5 networks");
    } else {
      for (JsonVariantConst n : more.as<JsonArrayConst>()) {
        JsonVariantConst p = n["pass"];
        if (!strLenIn(n["ssid"], 1, 32) || !p.is<const char *>() || !(strlen(p.as<const char *>()) == 0 || strLenIn(p, 8, 63))) {
          err("wifi.more", "Each network needs a name, and a password of 8 to 63 characters or none");
          break;
        }
      }
    }
  }
  if (!isDeviceName(d["device"]["name"])) err("device.name", "Use 1-24 lowercase letters, digits or dashes");
  if (!strLenIn(d["device"]["admin_pass"], 0, 64)) err("device.admin_pass", "Password is too long");

  JsonVariant nodes = d["nodes"];
  if (!nodes.is<JsonArray>() || nodes.size() < 1 || nodes.size() > CFG_MAX_NODES) {
    err("nodes", M_NODE);
  } else {
    for (size_t i = 0; i < nodes.size(); i++) {
      std::string p = "nodes[" + std::to_string(i) + "]";
      JsonVariant n = nodes[i];
      NodeUrl u;
      if (!n.is<JsonObject>() || !n["url"].is<const char *>() || !parseNodeUrl(n["url"].as<const char *>(), u)) {
        err(p + ".url", M_NODE);
        continue;
      }
      if (!n["insecure"].is<bool>()) {
        err(p + ".insecure", M_NODE);
        continue;
      }
      if (!u.tls && n["insecure"].as<bool>()) err(p + ".insecure", M_NODE);
      if (!u.tls && !isLocalHost(u.host)) err(p + ".url", M_WS_LOCAL);
    }
  }

  JsonVariant pairs = d["pairs"];
  if (!pairs.is<JsonArray>() || pairs.size() < 1 || pairs.size() > CFG_MAX_PAIRS) {
    err("pairs", "Add 1 to 4 pairs");
  } else {
    for (size_t i = 0; i < pairs.size(); i++) {
      std::string p = "pairs[" + std::to_string(i) + "]";
      JsonVariant pr = pairs[i];
      if (!strLenIn(pr["label"], 1, 12, true)) err(p + ".label", "Label must be 1-12 characters");
      std::string norm;
      if (!pr["currency"].is<const char *>() || !currency::normalize(pr["currency"].as<const char *>(), norm))
        err(p + ".currency", "Currency must be a 3-character code, a 4-20 character name, or 40 hex characters");
      else
        pr["currency"] = norm;
      if (!pr["issuer"].is<const char *>() || !currency::isValidAddress(pr["issuer"].as<const char *>()))
        err(p + ".issuer", "Issuer is not a valid XRPL address");
      if (!strLenIn(pr["symbol"], 0, 4, true)) err(p + ".symbol", "Symbol must be 4 characters or fewer");
      if (!isIntIn(pr["decimals"], 0, 8)) err(p + ".decimals", "Decimals must be 0-8");
      bool aOk = isLevel(pr["above"]), bOk = isLevel(pr["below"]);
      if (!pr["flip"].is<bool>()) err(p + ".flip", "Must be on or off");
      if (!aOk) err(p + ".above", M_LEVEL);
      if (!bOk) err(p + ".below", M_LEVEL);
      if (aOk && bOk) {
        double a = pr["above"].as<double>(), b = pr["below"].as<double>();
        if (a > 0 && b > 0 && b >= a) err(p + ".below", "Below must be lower than above");
      }
    }
  }

  {
    JsonVariantConst ps = d["price_source"];
    const char *s = ps.is<const char *>() ? ps.as<const char *>() : "";
    if (strcmp(s, "auto") && strcmp(s, "book") && strcmp(s, "amm")) err("price_source", "Price source must be auto, book or amm");
  }
  if (!(isIntIn(d["rotate_s"], 0, 0) || isIntIn(d["rotate_s"], 5, 3600))) err("rotate_s", "Rotation must be off or 5-3600 seconds");
  if (!isIntIn(d["min_refresh_s"], 2, 60)) err("min_refresh_s", "Refresh must be 2-60 seconds");

  {
    JsonVariant views = d["views"];
    bool ok = views.is<JsonArray>() && views.size() >= 1 && views.size() <= (size_t)kViewCount;
    if (ok) {
      bool seen[kViewCount] = {};
      for (JsonVariant v : views.as<JsonArray>()) {
        int idx = -1;
        if (v.is<const char *>())
          for (int k = 0; k < kViewCount; k++)
            if (strcmp(v.as<const char *>(), kViewNames[k]) == 0) idx = k;
        if (idx < 0 || seen[idx]) ok = false;
        else seen[idx] = true;
      }
    }
    if (!ok) err("views", "Pick at least one view");
  }

  {
    JsonVariant w = d["wallets"];
    if (!w.is<JsonArray>() || w.size() > CFG_MAX_WALLETS) {
      err("wallets", "Wallet is not a valid XRPL address");
    } else {
      for (size_t i = 0; i < w.size(); i++)
        if (!w[i].is<const char *>() || !currency::isValidAddress(w[i].as<const char *>()))
          err("wallets[" + std::to_string(i) + "]", "Wallet is not a valid XRPL address");
    }
  }

  {
    JsonVariantConst pct = d["alerts"]["pct"];
    bool ok = (pct.is<double>() || pct.is<long>());
    double v = pct.as<double>();
    if (!ok || !(v == 0 || (v >= 0.1 - 1e-9 && v <= 50))) err("alerts.pct", "Alert must be off or 0.1-50%");
  }
  if (!isIntIn(d["alerts"]["window_min"], 1, 60)) err("alerts.window_min", "Window must be 1-60 minutes");
  if (!isIntIn(d["alerts"]["flash_s"], 1, 30)) err("alerts.flash_s", "Flash must be 1-30 seconds");
  if (!isIntIn(d["alerts"]["timeout_s"], 0, 3600)) err("alerts.timeout_s", M_TIMEOUT);
  if (!d["alerts"]["led"].is<bool>()) err("alerts.led", "Must be on or off");

  {
    JsonVariant a = d["payments"]["address"];
    if (!a.is<const char *>() || (strlen(a.as<const char *>()) > 0 && !currency::isValidAddress(a.as<const char *>())))
      err("payments.address", "Address is not a valid XRPL address");
    JsonVariantConst m = d["payments"]["min_xrp"];
    double mv = isNumber(m) ? m.as<double>() : -1;
    if (!(mv >= 0 && mv <= 1e9)) err("payments.min_xrp", "Minimum must be 0 or more XRP");
  }
  if (!isIntIn(d["payments"]["timeout_s"], 0, 3600)) err("payments.timeout_s", M_TIMEOUT);
  if (!d["payments"]["led"].is<bool>()) err("payments.led", "Must be on or off");

  {
    JsonVariantConst u = d["mesh"]["url"];
    if (!u.is<const char *>() || strlen(u.as<const char *>()) > 400) {
      err("mesh.url", "Channel link is too long");
    } else if (*u.as<const char *>()) {
      mesh::Link l;
      std::string m;
      if (!mesh::parseShareUrl(u.as<const char *>(), l, m)) errs.push_back({"mesh.url", m});
    }
  }
  {
    JsonVariantConst r = d["mesh"]["role"];
    const char *s = r.is<const char *>() ? r.as<const char *>() : "";
    if (strcmp(s, "send") && strcmp(s, "receive"))
      err("mesh.role", "Role must be send or receive");
    else if (strcmp(s, "receive") == 0 && !*(d["mesh"]["url"] | ""))
      err("mesh.role", "Paste the channel link to receive");
  }
  if (!isIntIn(d["mesh"]["every_min"], 5, 1440)) err("mesh.every_min", "Send every 5 to 1440 minutes");
  if (!d["mesh"]["payments"].is<bool>()) err("mesh.payments", "Must be on or off");
  {
    JsonVariantConst dm = d["mesh"]["data_min"];
    if (!isIntIn(dm, 0, 60) || (dm.as<int>() > 0 && dm.as<int>() < 2))
      err("mesh.data_min", "Display feed must be off (0) or every 2 to 60 minutes");
  }

  if (!isIntIn(d["display"]["brightness"], 1, 255)) err("display.brightness", "Brightness must be 1-255");
  if (!d["display"]["flip"].is<bool>()) err("display.flip", "Must be on or off");
  if (!d["display"]["shift"].is<bool>()) err("display.shift", "Must be on or off");
  if (!isPosixTz(d["display"]["tz"])) err("display.tz", "Time zone is not valid");
  if (!d["display"]["sparkline"].is<bool>()) err("display.sparkline", "Must be on or off");
  if (!d["display"]["night"]["on"].is<bool>()) err("display.night.on", "Must be on or off");
  if (!isHHMM(d["display"]["night"]["start"])) err("display.night.start", "Use HH:MM");
  if (!isHHMM(d["display"]["night"]["end"])) err("display.night.end", "Use HH:MM");
  if (!isIntIn(d["display"]["night"]["brightness"], 1, 255)) err("display.night.brightness", "Brightness must be 1-255");

  return errs.empty();
}

void cfgMask(JsonDocument &d) {
  for (auto pr : {std::make_pair("wifi", "pass"), std::make_pair("device", "admin_pass"), std::make_pair("mesh", "url")}) {
    JsonVariant v = d[pr.first][pr.second];
    const char *s = v.is<const char *>() ? v.as<const char *>() : "";
    v.set(*s ? CFG_SECRET_MASK : "");
  }
  for (JsonVariant n : d["wifi"]["more"].as<JsonArray>()) n["pass"] = *(n["pass"] | "") ? CFG_SECRET_MASK : "";
}

bool cfgNeedsReboot(JsonVariantConst a, JsonVariantConst b) {
  std::string x, y;
  for (const char *k : {"wifi", "nodes"}) {
    x.clear();
    y.clear();
    serializeJson(a[k], x);
    serializeJson(b[k], y);
    if (x != y) return true;
  }
  // Receive-only changes how Wi-Fi, the XRPL client and the radio run, so it takes a restart.
  if (strcmp(a["mesh"]["role"] | "send", b["mesh"]["role"] | "send") != 0) return true;
  const char *na = a["device"]["name"] | "", *nb = b["device"]["name"] | "";
  return strcmp(na, nb) != 0;
}

const char *const kDefaultDeviceName = "xrp-ticker";
static std::string s_nameSuffix;

void cfgSetNameSuffix(const std::string &suffix) { s_nameSuffix = suffix; }
const std::string &cfgNameSuffix() { return s_nameSuffix; }

std::string cfgEffectiveName(const std::string &saved, const std::string &suffix) {
  if (saved == kDefaultDeviceName && !suffix.empty()) return saved + "-" + suffix;
  return saved;
}

void cfgToStruct(JsonVariantConst d, Config &c) {
  c.wifiSsid = d["wifi"]["ssid"] | "";
  c.wifiPass = d["wifi"]["pass"] | "";
  c.wifiMore.clear();
  for (JsonVariantConst n : d["wifi"]["more"].as<JsonArrayConst>()) c.wifiMore.push_back({n["ssid"] | "", n["pass"] | ""});
  c.name = cfgEffectiveName(d["device"]["name"] | kDefaultDeviceName, s_nameSuffix);
  c.adminPass = d["device"]["admin_pass"] | "";
  c.nodes.clear();
  for (JsonVariantConst n : d["nodes"].as<JsonArrayConst>()) c.nodes.push_back({n["url"] | "", n["insecure"] | false});
  c.pairs.clear();
  for (JsonVariantConst p : d["pairs"].as<JsonArrayConst>()) {
    PairCfg pc;
    pc.label = p["label"] | "";
    pc.currency = p["currency"] | "";
    pc.issuer = p["issuer"] | "";
    pc.flip = p["flip"] | false;
    pc.quoteSymbol = p["symbol"] | "";
    pc.symbol = pc.flip ? "" : pc.quoteSymbol;
    pc.decimals = p["decimals"] | 4;
    pc.above = p["above"] | 0.0;
    pc.below = p["below"] | 0.0;
    c.pairs.push_back(pc);
  }
  const char *ps = d["price_source"] | "auto";
  c.priceSource = strcmp(ps, "book") == 0 ? PriceSource::Book : strcmp(ps, "amm") == 0 ? PriceSource::Amm : PriceSource::Auto;
  c.rotateS = d["rotate_s"] | 0;
  c.minRefreshS = d["min_refresh_s"] | 4;
  c.views.clear();
  for (JsonVariantConst v : d["views"].as<JsonArrayConst>()) c.views.push_back(v | "");
  c.wallets.clear();
  for (JsonVariantConst v : d["wallets"].as<JsonArrayConst>()) c.wallets.push_back(v | "");
  c.alertPct = d["alerts"]["pct"] | 2.0f;
  c.alertWindowMin = d["alerts"]["window_min"] | 5;
  c.alertFlashS = d["alerts"]["flash_s"] | 3;
  c.alertTimeoutS = d["alerts"]["timeout_s"] | 0;
  c.alertLed = d["alerts"]["led"] | true;
  c.payAddress = d["payments"]["address"] | "";
  c.payMinXrp = d["payments"]["min_xrp"] | 0.1;
  c.payTimeoutS = d["payments"]["timeout_s"] | 0;
  c.payLed = d["payments"]["led"] | true;
  c.meshUrl = d["mesh"]["url"] | "";
  c.meshEveryMin = d["mesh"]["every_min"] | 15;
  c.meshReceive = strcmp(d["mesh"]["role"] | "send", "receive") == 0;
  c.meshPayments = d["mesh"]["payments"] | true;
  c.meshDataMin = d["mesh"]["data_min"] | 0;
  c.sparkline = d["display"]["sparkline"] | true;
  c.brightness = d["display"]["brightness"] | 255;
  c.flip = d["display"]["flip"] | true;
  c.shift = d["display"]["shift"] | true;
  c.tz = d["display"]["tz"] | "UTC0";
  c.nightOn = d["display"]["night"]["on"] | false;
  c.nightStart = d["display"]["night"]["start"] | "22:00";
  c.nightEnd = d["display"]["night"]["end"] | "07:00";
  c.nightBrightness = d["display"]["night"]["brightness"] | 16;
}

std::string cfgErrorsJson(const std::vector<CfgError> &errs) {
  JsonDocument d;
  JsonArray a = d.to<JsonArray>();
  for (auto &e : errs) {
    JsonObject o = a.add<JsonObject>();
    o["path"] = e.path;
    o["msg"] = e.msg;
  }
  std::string s;
  serializeJson(d, s);
  return s;
}
