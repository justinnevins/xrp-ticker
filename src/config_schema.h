// Config schema: defaults, merge, validation, masking and typed view.
// Pure C++ (ArduinoJson only), unit tested on the host.
#pragma once
#include <ArduinoJson.h>

#include <stdint.h>
#include <string>
#include <vector>

#define CFG_VERSION 1
#define CFG_MAX_NODES 3
#define CFG_MAX_MORE_WIFI 4  // saved networks besides wifi.ssid
#define CFG_MAX_PAIRS 4
#define CFG_MAX_WALLETS 10
#define CFG_SECRET_MASK "********"

struct CfgError {
  std::string path;
  std::string msg;
};

struct NodeUrl {
  bool tls = false;
  std::string host;
  uint16_t port = 0;
  std::string path = "/";
};

enum class PriceSource { Auto, Book, Amm };

struct NodeCfg {
  std::string url;
  bool insecure = false;
};

struct PairCfg {
  std::string label, currency, issuer, symbol;
  int decimals = 4;
  double above = 0, below = 0;  // price level alerts in the shown units, 0 = off
  bool flip = false;            // show the token priced in XRP
  std::string quoteSymbol;      // symbol of the token; `symbol` is empty when flipped
};

struct WifiNet {
  std::string ssid, pass;
};

struct Config {
  std::string wifiSsid, wifiPass;
  std::vector<WifiNet> wifiMore;  // other saved networks, tried after wifiSsid
  std::string name, adminPass;
  std::vector<NodeCfg> nodes;
  std::vector<PairCfg> pairs;
  PriceSource priceSource = PriceSource::Auto;
  int rotateS = 0;
  int minRefreshS = 4;
  std::vector<std::string> views;
  std::vector<std::string> wallets;
  float alertPct = 2.0f;
  int alertWindowMin = 5;
  int alertFlashS = 3;
  int alertTimeoutS = 0;  // price level overlay: 0 = until PRG
  bool alertLed = true;
  std::string payAddress;  // "" = payment alerts off
  double payMinXrp = 0.1;
  int payTimeoutS = 0;     // 0 = until PRG
  bool payLed = true;
  std::string meshUrl;     // Meshtastic channel share link, "" = off
  bool meshReceive = false; // role "receive": show prices heard on the channel, never transmit
  int meshEveryMin = 15;
  bool meshPayments = true;
  int meshDataMin = 0;     // ticker data frames for display nodes every N minutes, 0 = off
  bool sparkline = true;
  int brightness = 255;
  bool flip = true;
  bool shift = true;
  std::string tz = "UTC0";
  bool nightOn = false;
  std::string nightStart = "22:00", nightEnd = "07:00";
  int nightBrightness = 16;
};

// Writes the default config into d.
void cfgDefaults(JsonDocument &d);

// Merges incoming JSON into stored per the merge rules, drops unknown keys,
// normalizes currency codes and validates. On success writes the result to out
// and returns true; on failure fills errs and leaves out untouched.
bool cfgMerge(JsonVariantConst stored, JsonVariantConst incoming, JsonDocument &out, std::vector<CfgError> &errs);

// Validates (and normalizes currency codes in) a full config document.
bool cfgValidate(JsonDocument &d, std::vector<CfgError> &errs);

// Replaces set secrets with "********" and keeps empty ones as "".
void cfgMask(JsonDocument &d);

// Patch that makes (ssid, pass) the first network and keeps the previous ones saved.
void cfgAddNetworkPatch(JsonVariantConst stored, const char *ssid, const char *pass, JsonDocument &patch);

// True when Wi-Fi, device name or nodes differ (these need a reboot).
bool cfgNeedsReboot(JsonVariantConst before, JsonVariantConst after);

// Parses ws:// or wss://host[:port][/path]. Host is a name or IPv4.
bool parseNodeUrl(const std::string &url, NodeUrl &out);

// True for a private IPv4 (10/8, 172.16/12, 192.168/16), a .local name or a single-label name.
bool isLocalHost(const std::string &host);

// Factory device name. A ticker that still uses it is reachable as
// "<kDefaultDeviceName>-<suffix>" so two tickers on one network get different
// .local names.
extern const char *const kDefaultDeviceName;

// Sets the per-board suffix (4 lowercase hex digits of the MAC, same as the
// hotspot name XRPT-XXXX). Call before the first cfgToStruct. Empty = no suffix.
void cfgSetNameSuffix(const std::string &suffix);
const std::string &cfgNameSuffix();

// The name the ticker answers to: the saved name, or the default name plus the
// board suffix when the saved name is still the factory default.
std::string cfgEffectiveName(const std::string &saved, const std::string &suffix);

// Fills a typed Config from a validated document. c.name is the effective name.
void cfgToStruct(JsonVariantConst d, Config &c);

// Serializes errors as [{"path":"...","msg":"..."}].
std::string cfgErrorsJson(const std::vector<CfgError> &errs);
