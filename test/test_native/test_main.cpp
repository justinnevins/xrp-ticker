// Host unit tests: currency, config schema, price engine.
#include <ArduinoJson.h>
#include <unity.h>

#include <cmath>
#include <string>

#include "config_schema.h"
#include "currency.h"
#include "price_engine.h"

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
  return UNITY_END();
}
