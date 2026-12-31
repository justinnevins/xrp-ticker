// Host unit tests: currency, config schema, price engine.
#include <ArduinoJson.h>
#include <unity.h>

#include <cmath>
#include <string>

#include "config_schema.h"
#include "currency.h"
#include "payment.h"
#include "price_engine.h"
#include "aes_lite.h"
#include "mesh_proto.h"
#include "ticker_frame.h"
#include "feed.h"
#include "update_info.h"

void setUp() {}
void tearDown() {}

// ---------- currency ----------

static std::string norm(const char *s) {
  std::string out;
  return currency::normalize(s, out) ? out : std::string("REJECT");
}

void test_currency_usd_kept() { TEST_ASSERT_EQUAL_STRING("USD", norm("USD").c_str()); }
void test_currency_rlusd_hex() {
  TEST_ASSERT_EQUAL_STRING("524C555344000000000000000000000000000000", norm("RLUSD").c_str());
}
void test_currency_hex_round_trip() {
  std::string h = norm("534f4c4f00000000000000000000000000000000");
  TEST_ASSERT_EQUAL_STRING("534F4C4F00000000000000000000000000000000", h.c_str());
  TEST_ASSERT_EQUAL_STRING("SOLO", currency::displayName(h).c_str());
  TEST_ASSERT_EQUAL_STRING("RLUSD", currency::displayName(norm("RLUSD")).c_str());
  TEST_ASSERT_EQUAL_STRING("03A1B2...", currency::displayName("03A1B2C3D4000000000000000000000000000000").c_str());
}
void test_currency_rejects() {
  TEST_ASSERT_EQUAL_STRING("REJECT", norm("XRP").c_str());
  TEST_ASSERT_EQUAL_STRING("REJECT", norm("xrp").c_str());
  TEST_ASSERT_EQUAL_STRING("REJECT", norm("US").c_str());
  TEST_ASSERT_EQUAL_STRING("REJECT", norm("ABCDEFGHIJKLMNOPQRSTU").c_str());  // 21 chars
  TEST_ASSERT_EQUAL_STRING("REJECT", norm("0053414D00000000000000000000000000000000").c_str());
}

void test_addresses() {
  const char *good[] = {"rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B", "rMxCKbEDwqr76QuheSUMdEGf4B9xJ8m5De",
                        "rsoLo2S1kiGeCcn6hCUXVrCpGMWLrRrLZz", "rrrrrrrrrrrrrrrrrrrrrhoLvTp",
                        "rHb9CJAWyB4rj91VRWn96DkukG4bwdtyTh"};
  const char *bad[] = {"rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59C",  // bad checksum
                       "xvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B",  // wrong prefix
                       "rvYAfWj5gh67oV6f",                   // too short
                       "r0YAfWj5gh67oV6fW32ZzP3Aw4Eubs59B",  // '0' not in alphabet
                       ""};
  for (auto a : good) TEST_ASSERT_TRUE_MESSAGE(currency::isValidAddress(a), a);
  for (auto a : bad) TEST_ASSERT_FALSE_MESSAGE(currency::isValidAddress(a), a);
}

void test_sha256_vector() {
  unsigned char h[32];
  currency::sha256((const unsigned char *)"abc", 3, h);
  TEST_ASSERT_EQUAL_HEX8(0xba, h[0]);
  TEST_ASSERT_EQUAL_HEX8(0xad, h[31]);
}

// ---------- config ----------

static bool mergeStr(JsonDocument &stored, const char *incoming, JsonDocument &out, std::vector<CfgError> &errs) {
  JsonDocument in;
  deserializeJson(in, incoming);
  return cfgMerge(stored.as<JsonVariantConst>(), in.as<JsonVariantConst>(), out, errs);
}

static void expectError(const char *incoming, const char *path, const char *msg) {
  JsonDocument stored, out;
  cfgDefaults(stored);
  std::vector<CfgError> errs;
  bool ok = mergeStr(stored, incoming, out, errs);
  TEST_ASSERT_FALSE_MESSAGE(ok, incoming);
  bool found = false;
  for (auto &e : errs)
    if (e.path == path && e.msg == msg) found = true;
  if (!found) {
    std::string all = std::string(incoming) + " -> " + cfgErrorsJson(errs);
    TEST_FAIL_MESSAGE(all.c_str());
  }
}

static void expectOk(const char *incoming) {
  JsonDocument stored, out;
  cfgDefaults(stored);
  std::vector<CfgError> errs;
  bool ok = mergeStr(stored, incoming, out, errs);
  std::string m = std::string(incoming) + " -> " + cfgErrorsJson(errs);
  TEST_ASSERT_TRUE_MESSAGE(ok, m.c_str());
}

void test_effective_name() {
  TEST_ASSERT_EQUAL_STRING("xrp-ticker-7420", cfgEffectiveName("xrp-ticker", "7420").c_str());
  TEST_ASSERT_EQUAL_STRING("office", cfgEffectiveName("office", "7420").c_str());
  TEST_ASSERT_EQUAL_STRING("xrp-ticker", cfgEffectiveName("xrp-ticker", "").c_str());
  JsonDocument d;
  cfgDefaults(d);
  Config c;
  cfgSetNameSuffix("ca88");
  cfgToStruct(d, c);
  TEST_ASSERT_EQUAL_STRING("xrp-ticker-ca88", c.name.c_str());
  TEST_ASSERT_EQUAL_STRING("xrp-ticker", d["device"]["name"]);  // saved value is untouched
  cfgSetNameSuffix("");
}

void test_defaults_valid() {
  JsonDocument d;
  cfgDefaults(d);
  std::vector<CfgError> errs;
  TEST_ASSERT_TRUE(cfgValidate(d, errs));
  TEST_ASSERT_EQUAL_STRING("xrp-ticker", d["device"]["name"]);
  TEST_ASSERT_EQUAL_STRING("wss://xrplcluster.com:443/", d["nodes"][0]["url"]);
  TEST_ASSERT_EQUAL_STRING("XRP/USD", d["pairs"][0]["label"]);
  TEST_ASSERT_EQUAL(4, d["views"].size());
  Config c;
  cfgToStruct(d, c);
  TEST_ASSERT_EQUAL(2, (int)c.nodes.size());
  TEST_ASSERT_EQUAL(4, c.minRefreshS);
  TEST_ASSERT_TRUE(c.priceSource == PriceSource::Auto);
}

void test_each_rule_message() {
  expectError("{\"v\":2}", "v", "Unsupported config version");
  expectError("{\"wifi\":{\"ssid\":\"123456789012345678901234567890123\"}}", "wifi.ssid", "Wi-Fi name is too long");
  expectError("{\"wifi\":{\"pass\":\"short\"}}", "wifi.pass", "Wi-Fi password must be 8 to 63 characters");
  expectError("{\"device\":{\"name\":\"Bad_Name\"}}", "device.name", "Use 1-24 lowercase letters, digits or dashes");
  expectError("{\"device\":{\"name\":\"-lead\"}}", "device.name", "Use 1-24 lowercase letters, digits or dashes");
  expectError("{\"device\":{\"admin_pass\":\"12345678901234567890123456789012345678901234567890123456789012345\"}}",
              "device.admin_pass", "Password is too long");
  expectError("{\"nodes\":[{\"url\":\"http://x.com/\"}]}", "nodes[0].url",
              "Node must look like ws://host:port/ or wss://host:port/");
  expectError("{\"nodes\":[]}", "nodes", "Node must look like ws://host:port/ or wss://host:port/");
  expectError("{\"pairs\":[]}", "pairs", "Add 1 to 4 pairs");
  expectError("{\"pairs\":[{\"label\":\"ABCDEFGHIJKLM\",\"currency\":\"USD\",\"issuer\":\"rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B\"}]}",
              "pairs[0].label", "Label must be 1-12 characters");
  expectError("{\"pairs\":[{\"label\":\"A\",\"currency\":\"XRP\",\"issuer\":\"rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B\"}]}",
              "pairs[0].currency", "Currency must be a 3-character code, a 4-20 character name, or 40 hex characters");
  expectError("{\"pairs\":[{\"label\":\"A\",\"currency\":\"USD\",\"issuer\":\"rBAD\"}]}", "pairs[0].issuer",
              "Issuer is not a valid XRPL address");
  expectError("{\"pairs\":[{\"label\":\"A\",\"currency\":\"USD\",\"issuer\":\"rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B\",\"symbol\":\"USDXX\"}]}",
              "pairs[0].symbol", "Symbol must be 4 characters or fewer");
  expectError("{\"pairs\":[{\"label\":\"A\",\"currency\":\"USD\",\"issuer\":\"rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B\",\"decimals\":9}]}",
              "pairs[0].decimals", "Decimals must be 0-8");
  expectError("{\"price_source\":\"best\"}", "price_source", "Price source must be auto, book or amm");
  expectError("{\"rotate_s\":3}", "rotate_s", "Rotation must be off or 5-3600 seconds");
  expectError("{\"min_refresh_s\":1}", "min_refresh_s", "Refresh must be 2-60 seconds");
  expectError("{\"views\":[]}", "views", "Pick at least one view");
  expectError("{\"views\":[\"ticker\",\"ticker\"]}", "views", "Pick at least one view");
  expectError("{\"views\":[\"logo\",\"logo\"]}", "views", "Pick at least one view");
  expectError("{\"views\":[\"splash\"]}", "views", "Pick at least one view");
  expectError("{\"wallets\":[\"rNOPE\"]}", "wallets[0]", "Wallet is not a valid XRPL address");
  expectError("{\"alerts\":{\"pct\":0.05}}", "alerts.pct", "Alert must be off or 0.1-50%");
  expectError("{\"alerts\":{\"window_min\":61}}", "alerts.window_min", "Window must be 1-60 minutes");
  expectError("{\"alerts\":{\"flash_s\":0}}", "alerts.flash_s", "Flash must be 1-30 seconds");
  expectError("{\"display\":{\"brightness\":0}}", "display.brightness", "Brightness must be 1-255");
  expectError("{\"display\":{\"night\":{\"brightness\":256}}}", "display.night.brightness", "Brightness must be 1-255");
  expectError("{\"display\":{\"tz\":\"\"}}", "display.tz", "Time zone is not valid");
  expectError("{\"display\":{\"night\":{\"start\":\"25:00\"}}}", "display.night.start", "Use HH:MM");
  expectError("{\"display\":{\"night\":{\"end\":\"7am\"}}}", "display.night.end", "Use HH:MM");
}

void test_ws_local_rules() {
  expectOk("{\"nodes\":[{\"url\":\"ws://192.168.40.10:6006/\"}]}");
  expectOk("{\"nodes\":[{\"url\":\"ws://10.0.0.5:6006/\"}]}");
  expectOk("{\"nodes\":[{\"url\":\"ws://172.16.1.1:6006/\"}]}");
  expectOk("{\"nodes\":[{\"url\":\"ws://172.31.255.254:6006/\"}]}");
  expectOk("{\"nodes\":[{\"url\":\"ws://mynode.local:6006/\"}]}");
  expectOk("{\"nodes\":[{\"url\":\"ws://validator:6006/\"}]}");
  expectOk("{\"nodes\":[{\"url\":\"wss://192.168.1.2:6006/\",\"insecure\":true}]}");
  const char *m = "Unencrypted ws:// is only allowed for nodes on your local network";
  expectError("{\"nodes\":[{\"url\":\"ws://8.8.8.8:6006/\"}]}", "nodes[0].url", m);
  expectError("{\"nodes\":[{\"url\":\"ws://172.32.0.1:6006/\"}]}", "nodes[0].url", m);
  expectError("{\"nodes\":[{\"url\":\"ws://xrpl.example.com:6006/\"}]}", "nodes[0].url", m);
  expectError("{\"nodes\":[{\"url\":\"ws://192.168.1.2:6006/\",\"insecure\":true}]}", "nodes[0].insecure",
              "Node must look like ws://host:port/ or wss://host:port/");
  NodeUrl u;
  TEST_ASSERT_TRUE(parseNodeUrl("wss://xrplcluster.com", u));
  TEST_ASSERT_EQUAL(443, u.port);
  TEST_ASSERT_EQUAL_STRING("/", u.path.c_str());
  TEST_ASSERT_TRUE(parseNodeUrl("ws://192.168.40.10:6006/", u));
  TEST_ASSERT_EQUAL(6006, u.port);
  TEST_ASSERT_FALSE(u.tls);
  TEST_ASSERT_FALSE(parseNodeUrl("wss://host:70000/", u));
  TEST_ASSERT_FALSE(parseNodeUrl("wss://300.1.1.1/", u));
}

void test_merge_rules() {
  JsonDocument stored, out;
  cfgDefaults(stored);
  stored["wifi"]["ssid"] = "home";
  stored["wifi"]["pass"] = "secret123";
  stored["display"]["brightness"] = 100;
  std::vector<CfgError> errs;
  // deep merge: other display keys kept; absent keys keep stored
  TEST_ASSERT_TRUE(mergeStr(stored, "{\"display\":{\"flip\":false},\"unknown\":1,\"wifi\":{\"pass\":\"********\"}}", out, errs));
  TEST_ASSERT_EQUAL(100, out["display"]["brightness"].as<int>());
  TEST_ASSERT_FALSE(out["display"]["flip"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("secret123", out["wifi"]["pass"]);
  TEST_ASSERT_EQUAL_STRING("home", out["wifi"]["ssid"]);
  TEST_ASSERT_TRUE(out["unknown"].isNull());
  // arrays replace whole; unknown item keys dropped
  JsonDocument out2;
  TEST_ASSERT_TRUE(mergeStr(stored, "{\"nodes\":[{\"url\":\"wss://s1.ripple.com:443/\",\"extra\":1}],\"views\":[\"chart\"]}", out2, errs));
  TEST_ASSERT_EQUAL(1, out2["nodes"].size());
  TEST_ASSERT_TRUE(out2["nodes"][0]["extra"].isNull());
  TEST_ASSERT_FALSE(out2["nodes"][0]["insecure"].as<bool>());
  TEST_ASSERT_EQUAL(1, out2["views"].size());
  JsonDocument outViews;
  TEST_ASSERT_TRUE(mergeStr(stored, "{\"views\":[\"logo\",\"ticker\",\"chart\",\"portfolio\",\"network\"]}", outViews, errs));
  TEST_ASSERT_EQUAL(5, outViews["views"].size());
  TEST_ASSERT_EQUAL_STRING("logo", outViews["views"][0]);
  // mask with nothing stored becomes ""
  JsonDocument empty, out3;
  cfgDefaults(empty);
  TEST_ASSERT_TRUE(mergeStr(empty, "{\"device\":{\"admin_pass\":\"********\"}}", out3, errs));
  TEST_ASSERT_EQUAL_STRING("", out3["device"]["admin_pass"]);
  // currency normalized on save
  JsonDocument out4;
  TEST_ASSERT_TRUE(mergeStr(stored, "{\"pairs\":[{\"label\":\"XRP/RLUSD\",\"currency\":\"RLUSD\",\"issuer\":\"rMxCKbEDwqr76QuheSUMdEGf4B9xJ8m5De\"}]}", out4, errs));
  TEST_ASSERT_EQUAL_STRING("524C555344000000000000000000000000000000", out4["pairs"][0]["currency"]);
  // invalid input writes nothing
  JsonDocument out5;
  out5["marker"] = 1;
  TEST_ASSERT_FALSE(mergeStr(stored, "{\"rotate_s\":2,\"min_refresh_s\":100}", out5, errs));
  TEST_ASSERT_EQUAL(2, (int)errs.size());
  TEST_ASSERT_EQUAL(1, out5["marker"].as<int>());
  // reboot detection
  TEST_ASSERT_FALSE(cfgNeedsReboot(stored.as<JsonVariantConst>(), out.as<JsonVariantConst>()));
  TEST_ASSERT_TRUE(cfgNeedsReboot(stored.as<JsonVariantConst>(), out2.as<JsonVariantConst>()));
}

void test_masking() {
  JsonDocument d;
  cfgDefaults(d);
  d["wifi"]["pass"] = "secret123";
  cfgMask(d);
  TEST_ASSERT_EQUAL_STRING("********", d["wifi"]["pass"]);
  TEST_ASSERT_EQUAL_STRING("", d["device"]["admin_pass"]);
}

// ---------- price ----------

void test_ask_bid_from_quality() {
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2.4534, price::askFromQuality(0.0000024534));
  TEST_ASSERT_DOUBLE_WITHIN(0.00005, 2.4530, price::bidFromQuality(407664.0));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2.5, price::ammSpot(2500.0, 1000.0 * 1e6));
  TEST_ASSERT_TRUE(std::isnan(price::bidFromQuality(0)));
  TEST_ASSERT_TRUE(std::isnan(price::clean(-1)));
  TEST_ASSERT_TRUE(std::isnan(price::clean(INFINITY)));
}

void test_mid_rules() {
  double nan = NAN;
  price::Mid m = price::computeMid(2.4530, 2.4534, 2.4531, PriceSource::Auto);
  TEST_ASSERT_EQUAL_STRING("book", price::sourceName(m.source));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2.4532, m.mid);
  // spread over 2% -> amm
  m = price::computeMid(2.0, 2.2, 2.1, PriceSource::Auto);
  TEST_ASSERT_EQUAL_STRING("amm", price::sourceName(m.source));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2.1, m.mid);
  // one side only and no amm -> that side
  m = price::computeMid(nan, 2.2, nan, PriceSource::Auto);
  TEST_ASSERT_EQUAL_STRING("book", price::sourceName(m.source));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2.2, m.mid);
  // one side + amm -> amm
  m = price::computeMid(2.0, nan, 2.05, PriceSource::Auto);
  TEST_ASSERT_EQUAL_STRING("amm", price::sourceName(m.source));
  m = price::computeMid(2.0, 2.2, 2.1, PriceSource::Book);
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2.1, m.mid);
  TEST_ASSERT_EQUAL_STRING("book", price::sourceName(m.source));
  m = price::computeMid(2.0, 2.2, nan, PriceSource::Amm);
  TEST_ASSERT_EQUAL_STRING("none", price::sourceName(m.source));
  TEST_ASSERT_TRUE(std::isnan(m.mid));
}

void test_pct_over_window() {
  price::PairHistory h;
  h.reset(1);  // 6 samples
  TEST_ASSERT_TRUE(std::isnan(h.pct()));
  h.add(100.0, 0);
  TEST_ASSERT_TRUE(std::isnan(h.pct()));
  h.add(101.0, 10);
  TEST_ASSERT_DOUBLE_WITHIN(1e-6, 1.0, h.pct());
  // samples inside 10 s do not add
  h.add(150.0, 15);
  TEST_ASSERT_DOUBLE_WITHIN(1e-6, 1.0, h.pct());
  for (int i = 2; i <= 7; i++) h.add(100.0 + i, i * 10);
  // window holds 6 samples: 102..107 -> oldest 102, newest 107
  TEST_ASSERT_DOUBLE_WITHIN(1e-4, (107.0 - 102.0) / 102.0 * 100.0, h.pct());
}

void test_one_alert_per_window() {
  price::PairHistory h;
  h.reset(5);
  h.add(100.0, 0);
  h.add(103.0, 10);
  TEST_ASSERT_TRUE(h.checkAlert(2.0f, 10));
  TEST_ASSERT_FALSE(h.checkAlert(2.0f, 20));
  TEST_ASSERT_FALSE(h.checkAlert(2.0f, 10 + 299));
  TEST_ASSERT_TRUE(h.checkAlert(2.0f, 10 + 300));
  TEST_ASSERT_FALSE(h.checkAlert(0.0f, 1000));
}

void test_chart_one_per_minute() {
  price::PairHistory h;
  h.reset(5);
  TEST_ASSERT_EQUAL(0, h.chartCount());
  for (int s = 0; s < 180; s += 10) h.add(1.0 + s, s);  // minutes 0,1,2
  TEST_ASSERT_EQUAL(3, h.chartCount());
  TEST_ASSERT_EQUAL_FLOAT(51.0f, h.chartAt(0));   // last sample of minute 0 (s=50)
  TEST_ASSERT_EQUAL_FLOAT(111.0f, h.chartAt(1));  // s=110
  TEST_ASSERT_EQUAL_FLOAT(171.0f, h.chartAt(2));  // current minute
  float lo, hi;
  TEST_ASSERT_TRUE(h.chartRange(lo, hi));
  TEST_ASSERT_EQUAL_FLOAT(51.0f, lo);
  TEST_ASSERT_EQUAL_FLOAT(171.0f, hi);
  // fills to 1440 and keeps the newest
  for (uint32_t m = 3; m < 1500; m++) h.add((double)m, m * 60);
  TEST_ASSERT_EQUAL(1440, h.chartCount());
  TEST_ASSERT_EQUAL_FLOAT(1499.0f, h.chartAt(1439));
  TEST_ASSERT_EQUAL_FLOAT(60.0f, h.chartAt(0));
}


// ---------- v2.1: alerts, payments, sparkline ----------

static const char *ISS = "rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B";
static const char *ME = "rMxCKbEDwqr76QuheSUMdEGf4B9xJ8m5De";

void test_old_config_gains_new_keys() {
  // Shape saved by 2.0.x: no payments, no levels, no sparkline.
  const char *old = "{\"v\":1,\"wifi\":{\"ssid\":\"home\",\"pass\":\"secret123\"},\"device\":{\"name\":\"t1\",\"admin_pass\":\"\"},"
                    "\"nodes\":[{\"url\":\"ws://192.168.1.5:6006/\",\"insecure\":false}],"
                    "\"pairs\":[{\"label\":\"XRP/USD\",\"currency\":\"USD\",\"issuer\":\"rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B\",\"symbol\":\"$\",\"decimals\":4}],"
                    "\"price_source\":\"auto\",\"rotate_s\":0,\"min_refresh_s\":4,\"views\":[\"ticker\"],\"wallets\":[],"
                    "\"alerts\":{\"pct\":2.0,\"window_min\":5,\"flash_s\":3},"
                    "\"display\":{\"brightness\":200,\"flip\":true,\"shift\":true,\"tz\":\"UTC0\",\"night\":{\"on\":false,\"start\":\"22:00\",\"end\":\"07:00\",\"brightness\":16}}}";
  JsonDocument in, out;
  deserializeJson(in, old);
  std::vector<CfgError> errs;
  TEST_ASSERT_TRUE_MESSAGE(cfgMerge(JsonVariantConst(), in.as<JsonVariantConst>(), out, errs), cfgErrorsJson(errs).c_str());
  TEST_ASSERT_EQUAL_STRING("home", out["wifi"]["ssid"]);
  TEST_ASSERT_EQUAL_STRING("secret123", out["wifi"]["pass"]);
  TEST_ASSERT_EQUAL(200, out["display"]["brightness"].as<int>());
  TEST_ASSERT_TRUE(out["display"]["sparkline"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("", out["payments"]["address"]);
  TEST_ASSERT_EQUAL(0, out["pairs"][0]["above"].as<int>());
  Config c;
  cfgToStruct(out, c);
  TEST_ASSERT_TRUE(c.payAddress.empty());
  TEST_ASSERT_EQUAL(0, c.payTimeoutS);
  TEST_ASSERT_TRUE(c.payLed);
  TEST_ASSERT_TRUE(c.sparkline);
}

void test_alert_rules() {
  expectError("{\"payments\":{\"address\":\"rBAD\"}}", "payments.address", "Address is not a valid XRPL address");
  expectError("{\"payments\":{\"min_xrp\":-1}}", "payments.min_xrp", "Minimum must be 0 or more XRP");
  expectError("{\"payments\":{\"timeout_s\":3601}}", "payments.timeout_s", "Close after must be 0 (wait for the button) to 3600 seconds");
  expectError("{\"alerts\":{\"timeout_s\":-1}}", "alerts.timeout_s", "Close after must be 0 (wait for the button) to 3600 seconds");
  expectError("{\"pairs\":[{\"label\":\"A\",\"currency\":\"USD\",\"issuer\":\"rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B\",\"above\":-2}]}",
              "pairs[0].above", "Level must be 0 (off) or a positive price");
  expectError("{\"pairs\":[{\"label\":\"A\",\"currency\":\"USD\",\"issuer\":\"rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B\",\"above\":2,\"below\":3}]}",
              "pairs[0].below", "Below must be lower than above");
  expectOk("{\"payments\":{\"address\":\"rMxCKbEDwqr76QuheSUMdEGf4B9xJ8m5De\",\"min_xrp\":0,\"timeout_s\":30,\"led\":false}}");
  expectOk("{\"pairs\":[{\"label\":\"A\",\"currency\":\"USD\",\"issuer\":\"rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B\",\"above\":2.5,\"below\":1.75}]}");
}

static bool parsePay(const std::string &json, payment::Pay &p) {
  JsonDocument d;
  deserializeJson(d, json);
  return payment::parse(d.as<JsonVariantConst>(), ME, p);
}

static std::string txMsg(const char *amount, const char *delivered, const char *dest = nullptr, const char *result = "tesSUCCESS",
                         bool validated = true, unsigned flags = 0) {
  std::string s = "{\"type\":\"transaction\",\"validated\":";
  s += validated ? "true" : "false";
  s += ",\"engine_result\":\"" + std::string(result) + "\",\"transaction\":{\"TransactionType\":\"Payment\",\"Account\":\"";
  s += ISS;
  s += "\",\"Destination\":\"" + std::string(dest ? dest : ME) + "\",\"Amount\":" + amount + ",\"Flags\":" + std::to_string(flags) +
       ",\"hash\":\"ABC\"},\"meta\":{\"TransactionResult\":\"" + result + "\"";
  if (delivered) s += std::string(",\"delivered_amount\":") + delivered;
  s += "}}";
  return s;
}

void test_payment_parse() {
  payment::Pay p;
  TEST_ASSERT_TRUE(parsePay(txMsg("\"25000000\"", "\"25000000\""), p));
  TEST_ASSERT_TRUE(p.xrp);
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 25.0, p.value);
  TEST_ASSERT_EQUAL_STRING("ABC", p.hash.c_str());
  // partial payment: delivered_amount wins over Amount
  TEST_ASSERT_TRUE(parsePay(txMsg("\"99000000\"", "\"1500000\"", nullptr, "tesSUCCESS", true, 0x20000), p));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1.5, p.value);
  // IOU
  const char *iou = "{\"currency\":\"524C555344000000000000000000000000000000\",\"issuer\":\"rMxCKbEDwqr76QuheSUMdEGf4B9xJ8m5De\",\"value\":\"12.5\"}";
  TEST_ASSERT_TRUE(parsePay(txMsg(iou, iou), p));
  TEST_ASSERT_FALSE(p.xrp);
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 12.5, p.value);
  TEST_ASSERT_TRUE(payment::sameCurrency("524c555344000000000000000000000000000000", p.currency));
  // no delivered_amount: Amount only without the partial flag
  TEST_ASSERT_TRUE(parsePay(txMsg("\"2000000\"", nullptr), p));
  TEST_ASSERT_FALSE(parsePay(txMsg("\"2000000\"", nullptr, nullptr, "tesSUCCESS", true, 0x20000), p));
  TEST_ASSERT_FALSE(parsePay(txMsg("\"2000000\"", "\"unavailable\"", nullptr, "tesSUCCESS", true, 0x20000), p));
  // rejects
  TEST_ASSERT_FALSE(parsePay(txMsg("\"25000000\"", "\"25000000\"", ISS), p));                    // not to me
  TEST_ASSERT_FALSE(parsePay(txMsg("\"25000000\"", "\"25000000\"", nullptr, "tecPATH_DRY"), p));  // failed
  TEST_ASSERT_FALSE(parsePay(txMsg("\"25000000\"", "\"25000000\"", nullptr, "tesSUCCESS", false), p));  // not validated
  TEST_ASSERT_FALSE(parsePay("{\"type\":\"ledgerClosed\"}", p));
}

void test_fmt_amount() {
  TEST_ASSERT_EQUAL_STRING("25", payment::fmtAmount(25.0, 6).c_str());
  TEST_ASSERT_EQUAL_STRING("1,250.5", payment::fmtAmount(1250.5, 6).c_str());
  TEST_ASSERT_EQUAL_STRING("0.000001", payment::fmtAmount(0.000001, 6).c_str());
  TEST_ASSERT_EQUAL_STRING("1,000,000", payment::fmtAmount(1000000.0, 2).c_str());
  TEST_ASSERT_EQUAL_STRING("2.35", payment::fmtAmount(2.349, 2).c_str());
}

void test_level_watch() {
  price::LevelWatch w;
  TEST_ASSERT_EQUAL(0, w.check(2.00, 2.50, 1.80));  // arms
  TEST_ASSERT_EQUAL(0, w.check(2.40, 2.50, 1.80));
  TEST_ASSERT_EQUAL(1, w.check(2.51, 2.50, 1.80));  // crossed up
  TEST_ASSERT_EQUAL(0, w.check(2.495, 2.50, 1.80));  // hovering: not re-armed yet
  TEST_ASSERT_EQUAL(0, w.check(2.52, 2.50, 1.80));
  TEST_ASSERT_EQUAL(0, w.check(2.40, 2.50, 1.80));  // moved back 4%: re-armed
  TEST_ASSERT_EQUAL(1, w.check(2.60, 2.50, 1.80));
  TEST_ASSERT_EQUAL(-1, w.check(1.79, 2.50, 1.80));  // crossed down
  TEST_ASSERT_EQUAL(0, w.check(1.70, 2.50, 1.80));
  // already past the level when set: no alert until it crosses again
  price::LevelWatch v;
  TEST_ASSERT_EQUAL(0, v.check(3.0, 2.5, 0));
  TEST_ASSERT_EQUAL(0, v.check(3.1, 2.5, 0));
  // changing a level re-arms without firing
  TEST_ASSERT_EQUAL(0, v.check(3.1, 3.2, 0));
  TEST_ASSERT_EQUAL(1, v.check(3.25, 3.2, 0));
  // off
  price::LevelWatch o;
  TEST_ASSERT_EQUAL(0, o.check(1.0, 0, 0));
  TEST_ASSERT_EQUAL(0, o.check(100.0, 0, 0));
}

void test_sparkline_points() {
  price::PairHistory h;
  h.reset(5);
  float pts[70];
  TEST_ASSERT_EQUAL(0, price::sparkline(h, pts, 70));
  for (uint32_t m = 0; m < 10; m++) h.add((double)m + 1, m * 60);
  TEST_ASSERT_EQUAL(10, price::sparkline(h, pts, 70));
  TEST_ASSERT_EQUAL_FLOAT(1.0f, pts[0]);
  for (uint32_t m = 10; m < 1440; m++) h.add((double)m + 1, m * 60);
  TEST_ASSERT_EQUAL(70, price::sparkline(h, pts, 70));
  TEST_ASSERT_EQUAL_FLOAT(1440.0f, pts[69]);  // newest minute is the last point
  TEST_ASSERT_TRUE(pts[0] < pts[1]);
}


// ---------- AES + Meshtastic wire format ----------

static std::vector<uint8_t> hexv(const char *h) {
  std::vector<uint8_t> v;
  for (size_t i = 0; h[i] && h[i + 1]; i += 2) v.push_back((uint8_t)std::stoi(std::string(h + i, 2), nullptr, 16));
  return v;
}
static std::string hexs(const std::vector<uint8_t> &v) {
  std::string s;
  char b[3];
  for (uint8_t x : v) {
    snprintf(b, sizeof(b), "%02x", x);
    s += b;
  }
  return s;
}

void test_aes_fips197() {
  auto pt = hexv("00112233445566778899aabbccddeeff");
  uint8_t out[16];
  auto k128 = hexv("000102030405060708090a0b0c0d0e0f");
  TEST_ASSERT_TRUE(aes::encryptBlock(k128.data(), 16, pt.data(), out));
  TEST_ASSERT_EQUAL_STRING("69c4e0d86a7b0430d8cdb78070b4c55a", hexs(std::vector<uint8_t>(out, out + 16)).c_str());
  auto k256 = hexv("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  TEST_ASSERT_TRUE(aes::encryptBlock(k256.data(), 32, pt.data(), out));
  TEST_ASSERT_EQUAL_STRING("8ea2b7ca516745bfeafc49904b496089", hexs(std::vector<uint8_t>(out, out + 16)).c_str());
  TEST_ASSERT_FALSE(aes::encryptBlock(k128.data(), 24, pt.data(), out));
}

// Test links made with the Meshtastic Python protobufs; the keys are test values.
static const char *kL32 =
    "https://meshtastic.org/e/?add=true#CioSIBAREhMUFRYXGBkaGxwdHh8gISIjJCUmJygpKissLS4vGgZQcmljZXMSBggBOAFAAw";
static const char *kL16 = "https://meshtastic.org/e/?add=true#ChoSEKChoqOkpaanqKmqq6ytrq8aBlRpY2tlchIICAEQBDgDQAQ";

void test_mesh_parse_us_longfast() {
  mesh::Link l;
  std::string err;
  TEST_ASSERT_TRUE_MESSAGE(mesh::parseShareUrl(kL32, l, err), err.c_str());
  TEST_ASSERT_EQUAL_STRING("Prices", l.ch.name.c_str());
  TEST_ASSERT_EQUAL(32, (int)l.ch.key.size());
  TEST_ASSERT_EQUAL(62, l.ch.hash);
  TEST_ASSERT_EQUAL_STRING("US", l.radio.regionName.c_str());
  TEST_ASSERT_EQUAL_STRING("LongFast", l.radio.presetName.c_str());
  TEST_ASSERT_EQUAL(20, l.radio.slot);  // djb2("LongFast") % 104
  TEST_ASSERT_FLOAT_WITHIN(0.0005f, 906.875f, l.radio.freqMHz);
  TEST_ASSERT_EQUAL(11, l.radio.sf);
  TEST_ASSERT_EQUAL(5, l.radio.cr);
  TEST_ASSERT_EQUAL(22, l.radio.powerDbm);  // region allows 30, board caps at 22
  TEST_ASSERT_EQUAL(3, l.radio.hopLimit);
}

void test_mesh_parse_eu_preset_and_bare() {
  mesh::Link l;
  std::string err;
  std::string bare = strchr(kL16, '#') + 1;
  TEST_ASSERT_TRUE_MESSAGE(mesh::parseShareUrl(bare, l, err), err.c_str());
  TEST_ASSERT_EQUAL_STRING("EU_868", l.radio.regionName.c_str());
  TEST_ASSERT_EQUAL_STRING("MediumFast", l.radio.presetName.c_str());
  TEST_ASSERT_FLOAT_WITHIN(0.0005f, 869.525f, l.radio.freqMHz);
  TEST_ASSERT_EQUAL(9, l.radio.sf);
  TEST_ASSERT_EQUAL(10, l.radio.dutyPct);
  TEST_ASSERT_EQUAL(16, (int)l.ch.key.size());
  TEST_ASSERT_EQUAL(4, l.radio.hopLimit);
}

void test_mesh_parse_rejects() {
  mesh::Link l;
  std::string err;
  // two channels
  TEST_ASSERT_FALSE(mesh::parseShareUrl(
      "https://meshtastic.org/e/?add=true#CioSIBAREhMUFRYXGBkaGxwdHh8gISIjJCUmJygpKissLS4vGgZQcmljZXMKAxIBARIGCAE4AUAD", l,
      err));
  TEST_ASSERT_TRUE(err.find("one channel") != std::string::npos);
  // public default key
  TEST_ASSERT_FALSE(mesh::parseShareUrl("https://meshtastic.org/e/?add=true#CgsSAQEaBlByaWNlcxIGCAE4AUAD", l, err));
  TEST_ASSERT_TRUE(err.find("private") != std::string::npos);
  // no LoRa region
  TEST_ASSERT_FALSE(mesh::parseShareUrl(
      "https://meshtastic.org/e/?add=true#CioSIBAREhMUFRYXGBkaGxwdHh8gISIjJCUmJygpKissLS4vGgZQcmljZXM", l, err));
  TEST_ASSERT_FALSE(mesh::parseShareUrl("https://example.com/page", l, err));
  TEST_ASSERT_FALSE(mesh::parseShareUrl("not a link!!", l, err));
}

void test_mesh_explicit_slot() {
  mesh::Link l;
  std::string err;
  TEST_ASSERT_TRUE(mesh::parseShareUrl(
      "https://meshtastic.org/e/?add=true#CioSIBAREhMUFRYXGBkaGxwdHh8gISIjJCUmJygpKissLS4vGgZQcmljZXMSCAgBOAFAA1gU", l, err));
  TEST_ASSERT_EQUAL(20, l.radio.slot);
  TEST_ASSERT_FLOAT_WITHIN(0.0005f, 906.875f, l.radio.freqMHz);
}

// Expected bytes built independently with Python (cryptography AES-CTR + Meshtastic protobufs).
void test_mesh_packet_matches_reference() {
  mesh::Link l;
  std::string err;
  TEST_ASSERT_TRUE(mesh::parseShareUrl(kL32, l, err));
  auto f = mesh::textPacket(0x01020304u, 0xA1B2C3D4u, l, "XRP/USD 0.5000");
  TEST_ASSERT_EQUAL_STRING("ffffffff04030201d4c3b2a1633e0004191c5efddc637511af2bc03e3a9a53c754ea", hexs(f).c_str());
  TEST_ASSERT_EQUAL(723, (int)mesh::airtimeMs(l.radio, 66));  // LongFast, 66-byte frame
}

void test_mesh_price_line() {
  std::vector<mesh::Quote> qs(2);
  qs[0].label = "XRP/USD";
  qs[0].mid = 0.75991;
  qs[0].changePct = 3.71;
  qs[0].hours = 24;
  qs[0].hi = 0.7692;
  qs[0].lo = 0.7148;
  qs[1].label = "XRP/RLUSD";
  qs[1].mid = 0.76;
  qs[1].decimals = 2;
  TEST_ASSERT_EQUAL_STRING("XRP/USD 0.7599 +3.7%/24h H0.7692 L0.7148 | XRP/RLUSD 0.76", mesh::priceLine(qs).c_str());
  qs[1].mid = NAN;
  TEST_ASSERT_EQUAL_STRING("XRP/USD 0.7599 +3.7%/24h H0.7692 L0.7148", mesh::priceLine(qs).c_str());
}

void test_cfg_mesh() {
  JsonDocument stored, in, out;
  cfgDefaults(stored);
  std::vector<CfgError> errs;
  in["mesh"]["url"] = kL32;
  in["mesh"]["every_min"] = 10;
  TEST_ASSERT_TRUE(cfgMerge(stored.as<JsonVariantConst>(), in.as<JsonVariantConst>(), out, errs));
  Config c;
  cfgToStruct(out.as<JsonVariantConst>(), c);
  TEST_ASSERT_EQUAL_STRING(kL32, c.meshUrl.c_str());
  TEST_ASSERT_EQUAL(10, c.meshEveryMin);
  // masked on read, kept on save of the mask
  JsonDocument masked;
  masked.set(out);
  cfgMask(masked);
  TEST_ASSERT_EQUAL_STRING(CFG_SECRET_MASK, masked["mesh"]["url"].as<const char *>());
  JsonDocument again;
  TEST_ASSERT_TRUE(cfgMerge(out.as<JsonVariantConst>(), masked.as<JsonVariantConst>(), again, errs));
  TEST_ASSERT_EQUAL_STRING(kL32, again["mesh"]["url"].as<const char *>());
  // bad link and interval are rejected
  JsonDocument bad, o2;
  bad["mesh"]["url"] = "https://meshtastic.org/e/?add=true#CgsSAQEaBlByaWNlcxIGCAE4AUAD";
  bad["mesh"]["every_min"] = 2;
  TEST_ASSERT_FALSE(cfgMerge(stored.as<JsonVariantConst>(), bad.as<JsonVariantConst>(), o2, errs));
  TEST_ASSERT_EQUAL(2, (int)errs.size());
}

void test_cfg_saved_networks() {
  JsonDocument stored, out;
  cfgDefaults(stored);
  std::vector<CfgError> errs;
  TEST_ASSERT_TRUE(mergeStr(stored,
                            "{\"wifi\":{\"ssid\":\"home\",\"pass\":\"homepass1\",\"more\":[{\"ssid\":\"office\",\"pass\":\"officepw1\"},"
                            "{\"ssid\":\"cafe\",\"pass\":\"\"},{\"ssid\":\"home\",\"pass\":\"dupedupe1\"},{\"ssid\":\"\",\"pass\":\"\"}]}}",
                            out, errs));
  TEST_ASSERT_EQUAL(2, (int)out["wifi"]["more"].size());
  Config c;
  cfgToStruct(out.as<JsonVariantConst>(), c);
  TEST_ASSERT_EQUAL(2, (int)c.wifiMore.size());
  TEST_ASSERT_EQUAL_STRING("officepw1", c.wifiMore[0].pass.c_str());

  JsonDocument masked;
  masked.set(out);
  cfgMask(masked);
  TEST_ASSERT_EQUAL_STRING(CFG_SECRET_MASK, masked["wifi"]["more"][0]["pass"]);
  TEST_ASSERT_EQUAL_STRING("", masked["wifi"]["more"][1]["pass"]);

  // Forgetting the first network moves the next one up with its own password.
  JsonDocument next;
  TEST_ASSERT_TRUE(mergeStr(out, "{\"wifi\":{\"ssid\":\"office\",\"pass\":\"********\",\"more\":[{\"ssid\":\"cafe\",\"pass\":\"\"}]}}", next, errs));
  TEST_ASSERT_EQUAL_STRING("officepw1", next["wifi"]["pass"]);
  // A blank first network is filled from the list.
  TEST_ASSERT_TRUE(mergeStr(out, "{\"wifi\":{\"ssid\":\"\",\"pass\":\"\",\"more\":[{\"ssid\":\"office\",\"pass\":\"********\"}]}}", next, errs));
  TEST_ASSERT_EQUAL_STRING("office", next["wifi"]["ssid"]);
  TEST_ASSERT_EQUAL_STRING("officepw1", next["wifi"]["pass"]);
  TEST_ASSERT_EQUAL(0, (int)next["wifi"]["more"].size());
  // Setup over USB adds a network and keeps the others.
  JsonDocument patch;
  cfgAddNetworkPatch(out.as<JsonVariantConst>(), "phone", "phonepass1", patch);
  TEST_ASSERT_TRUE(cfgMerge(out.as<JsonVariantConst>(), patch.as<JsonVariantConst>(), next, errs));
  TEST_ASSERT_EQUAL_STRING("phone", next["wifi"]["ssid"]);
  TEST_ASSERT_EQUAL(3, (int)next["wifi"]["more"].size());
  TEST_ASSERT_EQUAL_STRING("homepass1", next["wifi"]["more"][0]["pass"]);

  TEST_ASSERT_FALSE(mergeStr(out, "{\"wifi\":{\"more\":[{\"ssid\":\"x\",\"pass\":\"short\"}]}}", next, errs));
  TEST_ASSERT_FALSE(mergeStr(out,
                             "{\"wifi\":{\"more\":[{\"ssid\":\"a\"},{\"ssid\":\"b\"},{\"ssid\":\"c\"},{\"ssid\":\"d\"},{\"ssid\":\"e\"}]}}",
                             next, errs));
}

void test_cfg_pair_flip() {
  JsonDocument stored, out;
  cfgDefaults(stored);
  std::vector<CfgError> errs;
  Config c;
  cfgToStruct(stored.as<JsonVariantConst>(), c);
  TEST_ASSERT_FALSE(c.pairs[0].flip);
  TEST_ASSERT_TRUE(mergeStr(stored,
                            "{\"pairs\":[{\"label\":\"USD/XRP\",\"currency\":\"USD\",\"issuer\":\"rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B\",\"symbol\":\"$\",\"flip\":true}]}",
                            out, errs));
  cfgToStruct(out.as<JsonVariantConst>(), c);
  TEST_ASSERT_TRUE(c.pairs[0].flip);
  TEST_ASSERT_EQUAL_STRING("", c.pairs[0].symbol.c_str());
  TEST_ASSERT_EQUAL_STRING("$", c.pairs[0].quoteSymbol.c_str());
  TEST_ASSERT_EQUAL_DOUBLE(2.0, price::invert(0.5));
  TEST_ASSERT_TRUE(!price::has(price::invert(0)));
  TEST_ASSERT_TRUE(!price::has(price::invert(NAN)));
  TEST_ASSERT_EQUAL_DOUBLE(0.5, price::quotePerXrp(2.0, true));
  TEST_ASSERT_EQUAL_DOUBLE(2.0, price::quotePerXrp(2.0, false));
}

// ---------- ticker data frames + receive decode ----------

void test_frame_state_roundtrip() {
  tf::State st;
  st.time = 1797529510;
  st.seq = 513;
  st.everyMin = 5;
  tf::Pair a;
  a.label = "XRP/RLUSD";
  a.decimals = 4;
  a.mid = 0.7575f;
  a.hasChange = true;
  a.changePct = 3.21f;
  a.hours = 24;
  a.hasRange = true;
  a.hi = 0.7692f;
  a.lo = 0.7148f;
  tf::Pair b;
  b.label = "XRP/USD";
  b.mid = 0.7746f;
  b.hasChange = true;
  b.changePct = -12.345f;
  b.hours = 6;
  tf::Pair c;
  c.label = "XRP/USDC";
  c.mid = 0.7577f;
  st.pairs = {a, b, c};
  auto v = tf::encode(st);
  TEST_ASSERT_TRUE(v.size() < 100);
  tf::State o;
  tf::Alert al;
  TEST_ASSERT_EQUAL(tf::kState, tf::decode(v.data(), v.size(), o, al));
  TEST_ASSERT_EQUAL_UINT32(1797529510u, o.time);
  TEST_ASSERT_EQUAL(513, o.seq);
  TEST_ASSERT_EQUAL(5, o.everyMin);
  TEST_ASSERT_EQUAL(3, (int)o.pairs.size());
  TEST_ASSERT_EQUAL_STRING("XRP/RLUSD", o.pairs[0].label.c_str());
  TEST_ASSERT_EQUAL_FLOAT(0.7575f, o.pairs[0].mid);
  TEST_ASSERT_TRUE(o.pairs[0].hasChange && o.pairs[0].hasRange);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 3.21f, o.pairs[0].changePct);
  TEST_ASSERT_EQUAL(24, o.pairs[0].hours);
  TEST_ASSERT_EQUAL_FLOAT(0.7148f, o.pairs[0].lo);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, -12.35f, o.pairs[1].changePct);
  TEST_ASSERT_FALSE(o.pairs[1].hasRange);
  TEST_ASSERT_FALSE(o.pairs[2].hasChange);
  // truncated and corrupted frames are rejected, never half-read
  for (size_t n = 0; n < v.size(); n++) TEST_ASSERT_EQUAL(tf::kNone, tf::decode(v.data(), n, o, al));
  auto bad = v;
  bad[1] = 2;  // newer version
  TEST_ASSERT_EQUAL(tf::kNone, tf::decode(bad.data(), bad.size(), o, al));
  bad = v;
  bad[2] = 9;  // unknown type
  TEST_ASSERT_EQUAL(tf::kNone, tf::decode(bad.data(), bad.size(), o, al));
  TEST_ASSERT_EQUAL_STRING("", o.pairs[0].symbol.c_str());
}

void test_frame_state_symbols() {
  tf::State st;
  tf::Pair a;
  a.label = "XRP/USD";
  a.mid = 2.34f;
  a.symbol = "$";
  tf::Pair b;
  b.label = "XRP/EUR";
  b.mid = 2.2f;
  b.symbol = "\xE2\x82\xAC";  // euro sign, UTF-8
  st.pairs = {a, b};
  auto plain = st;
  plain.pairs[0].symbol = plain.pairs[1].symbol = "";
  auto v = tf::encode(st);
  auto vp = tf::encode(plain);
  TEST_ASSERT_EQUAL(vp.size() + 1 + 2 + 4, v.size());  // trailer: count, two strings
  tf::State o;
  tf::Alert al;
  TEST_ASSERT_EQUAL(tf::kState, tf::decode(v.data(), v.size(), o, al));
  TEST_ASSERT_EQUAL_STRING("$", o.pairs[0].symbol.c_str());
  TEST_ASSERT_EQUAL_STRING("\xE2\x82\xAC", o.pairs[1].symbol.c_str());
  // a cut trailer keeps the prices and drops only the symbols
  TEST_ASSERT_EQUAL(tf::kState, tf::decode(v.data(), v.size() - 1, o, al));
  TEST_ASSERT_EQUAL(2, (int)o.pairs.size());
  TEST_ASSERT_EQUAL_STRING("", o.pairs[0].symbol.c_str());
  // the frame without the trailer is byte for byte the old format
  TEST_ASSERT_EQUAL(tf::kState, tf::decode(v.data(), vp.size(), o, al));
  TEST_ASSERT_EQUAL_FLOAT(2.2f, o.pairs[1].mid);
}

void test_frame_alert_roundtrip() {
  tf::Alert a;
  a.time = 7;
  a.seq = 9;
  a.kind = tf::kPayment;
  a.title = "PAYMENT RECEIVED";
  a.big = "250 XRP";
  a.sub = std::string(60, 'x');  // cut to kMaxText
  auto v = tf::encode(a);
  tf::State s;
  tf::Alert o;
  TEST_ASSERT_EQUAL(tf::kAlert, tf::decode(v.data(), v.size(), s, o));
  TEST_ASSERT_EQUAL(tf::kPayment, o.kind);
  TEST_ASSERT_EQUAL_STRING("250 XRP", o.big.c_str());
  TEST_ASSERT_EQUAL(40, (int)o.sub.size());
}

void test_mesh_decode_roundtrip() {
  mesh::Link l;
  std::string err;
  TEST_ASSERT_TRUE(mesh::parseShareUrl(kL32, l, err));
  // text packet from the sender decodes on the receiver
  auto f = mesh::textPacket(0x7c5cca88, 0x12345678, l, "XRP 0.7575 +3.2%");
  mesh::RxPacket p;
  TEST_ASSERT_TRUE(mesh::decodePacket(f.data(), f.size(), l.ch, p));
  TEST_ASSERT_EQUAL_HEX32(0x7c5cca88, p.from);
  TEST_ASSERT_EQUAL_HEX32(0x12345678, p.id);
  TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFF, p.to);
  TEST_ASSERT_EQUAL(mesh::kPortText, p.portnum);
  TEST_ASSERT_EQUAL_STRING("XRP 0.7575 +3.2%", std::string(p.payload.begin(), p.payload.end()).c_str());
  TEST_ASSERT_EQUAL(l.radio.hopLimit, p.hopLimit);
  TEST_ASSERT_EQUAL(l.radio.hopLimit, p.hopStart);
  // private-app data frame
  tf::State st;
  st.everyMin = 5;
  tf::Pair a;
  a.label = "XRP/USD";
  a.mid = 0.5f;
  st.pairs = {a};
  auto d = mesh::dataPacket(1, 2, l, tf::kPort, tf::encode(st));
  TEST_ASSERT_TRUE(mesh::decodePacket(d.data(), d.size(), l.ch, p));
  TEST_ASSERT_EQUAL(tf::kPort, p.portnum);
  tf::State o;
  tf::Alert al;
  TEST_ASSERT_EQUAL(tf::kState, tf::decode(p.payload.data(), p.payload.size(), o, al));
  TEST_ASSERT_EQUAL_FLOAT(0.5f, o.pairs[0].mid);
  // another channel's hash, a wrong key, and short frames are rejected
  mesh::Link other;
  TEST_ASSERT_TRUE(mesh::parseShareUrl(kL16, other, err));
  TEST_ASSERT_FALSE(mesh::decodePacket(f.data(), f.size(), other.ch, p));
  mesh::Channel wrong = l.ch;
  wrong.key[0] ^= 1;
  int ok = 0;
  for (uint32_t id = 1; id <= 50; id++) {
    auto g = mesh::textPacket(5, id, l, "XRP 0.7575 +3.2% H0.7692 L0.7148");
    if (mesh::decodePacket(g.data(), g.size(), wrong, p)) ok++;
  }
  TEST_ASSERT_TRUE(ok <= 2);
  TEST_ASSERT_FALSE(mesh::decodePacket(f.data(), 16, l.ch, p));
}

void test_cfg_mesh_data_min() {
  JsonDocument stored, in, out;
  cfgDefaults(stored);
  std::vector<CfgError> errs;
  Config c;
  cfgToStruct(stored.as<JsonVariantConst>(), c);
  TEST_ASSERT_EQUAL(0, c.meshDataMin);
  in["mesh"]["data_min"] = 5;
  TEST_ASSERT_TRUE(cfgMerge(stored.as<JsonVariantConst>(), in.as<JsonVariantConst>(), out, errs));
  cfgToStruct(out.as<JsonVariantConst>(), c);
  TEST_ASSERT_EQUAL(5, c.meshDataMin);
  for (int bad : {1, 61, -1}) {
    JsonDocument b, o;
    b["mesh"]["data_min"] = bad;
    TEST_ASSERT_FALSE(cfgMerge(stored.as<JsonVariantConst>(), b.as<JsonVariantConst>(), o, errs));
  }
}

void test_cfg_mesh_role() {
  JsonDocument stored, out;
  cfgDefaults(stored);
  std::vector<CfgError> errs;
  Config c;
  cfgToStruct(stored.as<JsonVariantConst>(), c);
  TEST_ASSERT_FALSE(c.meshReceive);
  // Receive needs a channel link.
  JsonDocument noLink;
  noLink["mesh"]["role"] = "receive";
  TEST_ASSERT_FALSE(cfgMerge(stored.as<JsonVariantConst>(), noLink.as<JsonVariantConst>(), out, errs));
  TEST_ASSERT_EQUAL_STRING("mesh.role", errs[0].path.c_str());
  JsonDocument bad;
  bad["mesh"]["role"] = "both";
  TEST_ASSERT_FALSE(cfgMerge(stored.as<JsonVariantConst>(), bad.as<JsonVariantConst>(), out, errs));
  JsonDocument in;
  in["mesh"]["role"] = "receive";
  in["mesh"]["url"] = kL32;
  TEST_ASSERT_TRUE(cfgMerge(stored.as<JsonVariantConst>(), in.as<JsonVariantConst>(), out, errs));
  cfgToStruct(out.as<JsonVariantConst>(), c);
  TEST_ASSERT_TRUE(c.meshReceive);
  // Changing the role restarts the ticker.
  TEST_ASSERT_TRUE(cfgNeedsReboot(stored.as<JsonVariantConst>(), out.as<JsonVariantConst>()));
  TEST_ASSERT_FALSE(cfgNeedsReboot(out.as<JsonVariantConst>(), out.as<JsonVariantConst>()));
}

void test_feed_history_follows_time() {
  TEST_ASSERT_EQUAL(900, (int)feed::staleAfterS(5));
  TEST_ASSERT_EQUAL(900, (int)feed::staleAfterS(0));
  price::PairHistory h;
  h.reset(5);
  feed::addPrice(h, NAN, 0, 1.0, 600, 900);
  TEST_ASSERT_EQUAL(1, h.chartCount());
  feed::addPrice(h, 1.0, 600, 2.0, 900, 900);  // 5 minutes later: one point per minute
  TEST_ASSERT_EQUAL(6, h.chartCount());
  TEST_ASSERT_EQUAL_FLOAT(1.0f, h.chartAt(4));
  TEST_ASSERT_EQUAL_FLOAT(2.0f, h.chartAt(5));
  feed::addPrice(h, 2.0, 900, 3.0, 6000, 900);  // after an outage nothing is filled in
  TEST_ASSERT_EQUAL(7, h.chartCount());
}

void test_feed_labels_and_duplicates() {
  std::string labels[2] = {"XRP/USD", "XRP/EUR"};
  TEST_ASSERT_EQUAL(1, feed::findLabel(labels, 2, "XRP/EUR"));
  TEST_ASSERT_EQUAL(-1, feed::findLabel(labels, 2, "XRP/GBP"));
  feed::Seen seen;
  TEST_ASSERT_FALSE(seen.check(1, 100));
  TEST_ASSERT_TRUE(seen.check(1, 100));  // a relayed copy
  TEST_ASSERT_FALSE(seen.check(2, 100));
}

static const char *kVersionFile =
    "{\"version\":\"2.10.0\",\"boards\":{\"v3\":{\"file\":\"xrp-ticker-app.bin\",\"size\":1000,\"sig\":\"AAAA\"},"
    "\"v4\":{\"file\":\"xrp-ticker-v4-app.bin\",\"size\":2000,\"sig\":\"BBBB\"}}}";

void test_update_version_file_picks_the_board() {
  upd::Info i;
  TEST_ASSERT_TRUE(upd::parseVersionFile(kVersionFile, "v4", i));
  TEST_ASSERT_EQUAL_STRING("2.10.0", i.version.c_str());
  TEST_ASSERT_EQUAL_STRING("xrp-ticker-v4-app.bin", i.file.c_str());
  TEST_ASSERT_EQUAL_UINT32(2000, i.size);
  TEST_ASSERT_FALSE(upd::parseVersionFile(kVersionFile, "v5", i));
}

void test_update_version_file_refuses_bad_fields() {
  upd::Info i;
  TEST_ASSERT_FALSE(upd::parseVersionFile("<html>", "v3", i));
  TEST_ASSERT_FALSE(upd::parseVersionFile("{\"version\":\"2.10.0-rc1\",\"boards\":{\"v3\":{\"file\":\"a.bin\",\"size\":1,\"sig\":\"A\"}}}", "v3", i));
  TEST_ASSERT_FALSE(upd::parseVersionFile("{\"version\":\"2.10.0\",\"boards\":{\"v3\":{\"file\":\"../a.bin\",\"size\":1,\"sig\":\"A\"}}}", "v3", i));
  TEST_ASSERT_FALSE(upd::parseVersionFile("{\"version\":\"2.10.0\",\"boards\":{\"v3\":{\"file\":\"http://x/a\",\"size\":1,\"sig\":\"A\"}}}", "v3", i));
  TEST_ASSERT_FALSE(upd::parseVersionFile("{\"version\":\"2.10.0\",\"boards\":{\"v3\":{\"file\":\"a.bin\",\"size\":9999999,\"sig\":\"A\"}}}", "v3", i));
  TEST_ASSERT_FALSE(upd::parseVersionFile("{\"version\":\"2.10.0\",\"boards\":{\"v3\":{\"file\":\"a.bin\",\"size\":1}}}", "v3", i));
}

void test_update_newer_versions_only() {
  TEST_ASSERT_TRUE(upd::isNewer("2.10.0", "2.9.0"));
  TEST_ASSERT_TRUE(upd::isNewer("3.0.0", "2.9.9"));
  TEST_ASSERT_TRUE(upd::isNewer("2.9.1", "2.9.0-4-gabc1234"));
  TEST_ASSERT_FALSE(upd::isNewer("2.9.0", "2.9.0"));
  TEST_ASSERT_FALSE(upd::isNewer("2.9.0", "2.9.0-4-gabc1234"));
  TEST_ASSERT_FALSE(upd::isNewer("2.8.0", "2.9.0"));
  TEST_ASSERT_FALSE(upd::isNewer("", "2.9.0"));
  TEST_ASSERT_FALSE(upd::isNewer("2.10.0", "abc1234"));
}

void test_update_trial_needs_a_price() {
  upd::Health h;
  h.wifiConfigured = true;
  h.pairs = 1;
  h.nodeConnected = true;
  h.upMs = upd::kSettleMs;
  TEST_ASSERT_TRUE(upd::judge(h) == upd::Verdict::Wait);
  h.upMs = upd::kTrialMs;
  TEST_ASSERT_TRUE(upd::judge(h) == upd::Verdict::GoBack);
  h.upMs = 5000;
  h.priceShown = true;
  TEST_ASSERT_TRUE(upd::judge(h) == upd::Verdict::Keep);
}

void test_update_trial_without_a_price() {
  upd::Health h;
  h.upMs = upd::kSettleMs - 1;  // no Wi-Fi set up
  TEST_ASSERT_TRUE(upd::judge(h) == upd::Verdict::Wait);
  h.upMs = upd::kSettleMs;
  TEST_ASSERT_TRUE(upd::judge(h) == upd::Verdict::Keep);
  h.receiveOnly = true;  // the radio has to listen
  TEST_ASSERT_TRUE(upd::judge(h) == upd::Verdict::Wait);
  h.radioOk = true;
  TEST_ASSERT_TRUE(upd::judge(h) == upd::Verdict::Keep);
  upd::Health s;
  s.wifiConfigured = true;
  s.manualSetup = true;
  TEST_ASSERT_TRUE(upd::judge(s) == upd::Verdict::Keep);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_currency_usd_kept);
  RUN_TEST(test_currency_rlusd_hex);
  RUN_TEST(test_currency_hex_round_trip);
  RUN_TEST(test_currency_rejects);
  RUN_TEST(test_addresses);
  RUN_TEST(test_sha256_vector);
  RUN_TEST(test_defaults_valid);
  RUN_TEST(test_each_rule_message);
  RUN_TEST(test_ws_local_rules);
  RUN_TEST(test_merge_rules);
  RUN_TEST(test_masking);
  RUN_TEST(test_ask_bid_from_quality);
  RUN_TEST(test_mid_rules);
  RUN_TEST(test_pct_over_window);
  RUN_TEST(test_one_alert_per_window);
  RUN_TEST(test_chart_one_per_minute);
  RUN_TEST(test_old_config_gains_new_keys);
  RUN_TEST(test_alert_rules);
  RUN_TEST(test_payment_parse);
  RUN_TEST(test_fmt_amount);
  RUN_TEST(test_level_watch);
  RUN_TEST(test_sparkline_points);
  RUN_TEST(test_aes_fips197);
  RUN_TEST(test_mesh_parse_us_longfast);
  RUN_TEST(test_mesh_parse_eu_preset_and_bare);
  RUN_TEST(test_mesh_parse_rejects);
  RUN_TEST(test_mesh_explicit_slot);
  RUN_TEST(test_mesh_packet_matches_reference);
  RUN_TEST(test_mesh_price_line);
  RUN_TEST(test_cfg_mesh);
  RUN_TEST(test_frame_state_roundtrip);
  RUN_TEST(test_frame_state_symbols);
  RUN_TEST(test_frame_alert_roundtrip);
  RUN_TEST(test_mesh_decode_roundtrip);
  RUN_TEST(test_cfg_mesh_data_min);
  RUN_TEST(test_effective_name);
  RUN_TEST(test_cfg_mesh_role);
  RUN_TEST(test_cfg_saved_networks);
  RUN_TEST(test_cfg_pair_flip);
  RUN_TEST(test_feed_history_follows_time);
  RUN_TEST(test_feed_labels_and_duplicates);
  RUN_TEST(test_update_version_file_picks_the_board);
  RUN_TEST(test_update_version_file_refuses_bad_fields);
  RUN_TEST(test_update_newer_versions_only);
  RUN_TEST(test_update_trial_needs_a_price);
  RUN_TEST(test_update_trial_without_a_price);
  return UNITY_END();
}
