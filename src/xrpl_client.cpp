// XRPL WebSocket client: failover, ledger stream, price rounds, AMM, portfolio, test helpers.
#include "xrpl_client.h"

#include <WiFi.h>
#include <WebSocketsClient.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <math.h>
#include <stdlib.h>

#include <functional>
#include <string>
#include <vector>

#include "certs.h"
#include "config_schema.h"
#include "currency.h"
#include "notify.h"
#include "payment.h"
#include "price_engine.h"
#include "serial_cmd.h"
#include "state.h"

namespace {

// ---------------------------------------------------------------------------------------------
// Shared helpers (used by the long-lived client and by the test helpers)
// ---------------------------------------------------------------------------------------------

const uint32_t kReconnectOff = 3600000UL;  // library auto-reconnect effectively disabled
const uint32_t kConnectTimeoutMs = 12000;
const uint32_t kSilenceMs = 30000;
const uint32_t kReplyExpiryMs = 10000;
const uint32_t kPrimaryRetryMs = 600000;
const uint32_t kPortfolioEveryMs = 60000;
const uint32_t kServerInfoEveryMs = 30000;
const uint32_t kNoLedgerMs = 15000;
const uint32_t kNoLedgerRoundMs = 5000;
const uint32_t kTestTimeoutMs = 8000;
const int kPendingSlots = 32;

// Keeps only the reply fields the client reads. Built once, read-only afterwards.
const JsonDocument &replyFilter() {
  struct Holder {
    JsonDocument d;
    Holder() {
      d["id"] = true;
      d["status"] = true;
      d["error"] = true;
      d["type"] = true;
      d["ledger_index"] = true;
      d["result"]["ledger_index"] = true;
      d["result"]["offers"][0]["quality"] = true;
      d["result"]["amm"]["amount"] = true;
      d["result"]["amm"]["amount2"]["value"] = true;
      d["result"]["info"]["server_state"] = true;
      d["result"]["info"]["build_version"] = true;
      d["result"]["info"]["validated_ledger"]["seq"] = true;
      d["result"]["account_data"]["Balance"] = true;
      // Transaction stream (payments to the watched address).
      d["validated"] = true;
      d["engine_result"] = true;
      d["hash"] = true;
      for (const char *t : {"transaction", "tx_json"}) {
        for (const char *k : {"TransactionType", "Account", "Destination", "Amount", "DeliverMax", "Flags", "hash"})
          d[t][k] = true;
      }
      d["meta"]["TransactionResult"] = true;
      d["meta"]["delivered_amount"] = true;
    }
  };
  static Holder h;
  return h.d;
}

bool parseReply(const uint8_t *p, size_t n, JsonDocument &doc) {
  doc.clear();
  DeserializationError e =
      deserializeJson(doc, reinterpret_cast<const char *>(p), n, DeserializationOption::Filter(replyFilter()));
  return !e;
}

double toNum(JsonVariantConst v) {
  if (v.is<const char *>()) {
    const char *s = v.as<const char *>();
    if (!s || !*s) return NAN;
    char *end = nullptr;
    double x = strtod(s, &end);
    if (end == s) return NAN;
    return x;
  }
  if (v.is<double>()) return v.as<double>();
  return NAN;
}

bool replyOk(JsonDocument &d) {
  if (!d["error"].isNull()) return false;
  const char *st = d["status"] | "";
  return strcmp(st, "success") == 0;
}

bool errorIs(JsonDocument &d, const char *name) {
  const char *e = d["error"] | "";
  return strcmp(e, name) == 0;
}

// Price from a book_offers reply; NaN when there is no first offer.
double bookPrice(JsonDocument &d, bool ask) {
  JsonVariantConst q = d["result"]["offers"][0]["quality"];
  if (q.isNull()) return NAN;
  double x = toNum(q);
  if (!(x == x) || isinf(x) || x <= 0) return NAN;
  return price::clean(ask ? price::askFromQuality(x) : price::bidFromQuality(x));
}

// Price from an amm_info reply; NaN when there is no pool.
double ammPrice(JsonDocument &d) {
  JsonVariantConst a = d["result"]["amm"];
  if (a.isNull()) return NAN;
  double drops = toNum(a["amount"]);
  double v = toNum(a["amount2"]["value"]);
  if (!(drops == drops) || !(v == v)) return NAN;
  return price::ammSpot(v, drops);
}

bool noPoolError(JsonDocument &d) { return errorIs(d, "actNotFound") || errorIs(d, "ammNotFound"); }

String bookRequest(uint32_t id, bool ask, const std::string &cur, const std::string &iss) {
  JsonDocument d;
  d["id"] = id;
  d["command"] = "book_offers";
  JsonObject xrp = d[ask ? "taker_gets" : "taker_pays"].to<JsonObject>();
  xrp["currency"] = "XRP";
  JsonObject iou = d[ask ? "taker_pays" : "taker_gets"].to<JsonObject>();
  iou["currency"] = cur.c_str();
  iou["issuer"] = iss.c_str();
  d["limit"] = 1;
  String s;
  serializeJson(d, s);
  return s;
}

String ammRequest(uint32_t id, const std::string &cur, const std::string &iss) {
  JsonDocument d;
  d["id"] = id;
  d["command"] = "amm_info";
  d["asset"]["currency"] = "XRP";
  d["asset2"]["currency"] = cur.c_str();
  d["asset2"]["issuer"] = iss.c_str();
  String s;
  serializeJson(d, s);
  return s;
}

String accountRequest(uint32_t id, const std::string &addr) {
  JsonDocument d;
  d["id"] = id;
  d["command"] = "account_info";
  d["account"] = addr.c_str();
  d["ledger_index"] = "validated";
  String s;
  serializeJson(d, s);
  return s;
}

String simpleRequest(uint32_t id, const char *command) {
  JsonDocument d;
  d["id"] = id;
  d["command"] = command;
  String s;
  serializeJson(d, s);
  return s;
}

String subscribeRequest(uint32_t id, const std::string &payAddr) {
  JsonDocument d;
  d["id"] = id;
  d["command"] = "subscribe";
  d["streams"][0] = "ledger";
  if (!payAddr.empty()) d["accounts"][0] = payAddr.c_str();
  String s;
  serializeJson(d, s);
  return s;
}

// Starts the connection described by nu. The library's own reconnect is switched off once the first
// loop() call has made the connection attempt (the first attempt needs an interval of 0).
//
// TLS goes through beginSslWithClientKey() with no client cert or key on purpose: WebSocketsClient
// 2.7.2 never initializes _client_cert/_client_key, so on a heap or stack object they hold garbage.
// When both were non-zero, NetworkClientSecure tried to parse that garbage as a client certificate
// during a verified connect (2.4.0 "LoadProhibited" in strlen at ssl_client.cpp:281; the earlier
// "Cache error" in mbedtls_x509_crt_parse fits too). Passing nullptr sets both fields.
void beginWs(WebSocketsClient &ws, const NodeUrl &nu, bool insecure, NodeTls &tls) {
  if (!nu.tls) {
    ws.begin(nu.host.c_str(), nu.port, nu.path.c_str());
    tls = NodeTls::None;
  } else if (insecure) {
    // No CA, no bundle and no fingerprint: the library calls setInsecure().
    ws.beginSslWithClientKey(nu.host.c_str(), nu.port, nu.path.c_str(), nullptr, nullptr, nullptr);
    tls = NodeTls::Unverified;
  } else {
    ws.beginSslWithClientKey(nu.host.c_str(), nu.port, nu.path.c_str(), XRPT_CA_BUNDLE, nullptr, nullptr);
    tls = NodeTls::Verified;
  }
  ws.setReconnectInterval(0);
}

bool healthyState(const char *s) {
  return s && (strcmp(s, "full") == 0 || strcmp(s, "proposing") == 0 || strcmp(s, "validating") == 0);
}

// ---------------------------------------------------------------------------------------------
// Long-lived client task
// ---------------------------------------------------------------------------------------------

enum class Kind : uint8_t { None, Ask, Bid, Amm, Account, ServerInfo, Subscribe };

struct Pending {
  bool used = false;
  Kind kind = Kind::None;
  int8_t idx = 0;
  uint32_t id = 0;
  uint32_t gen = 0;
  uint32_t sentMs = 0;
};

struct PairRound {
  bool active = false;
  bool waitAsk = false, waitBid = false, waitAmm = false;
  bool bad = false;     // a reply was missing or failed
  int answered = 0;     // genuine replies
  double ask = NAN, bid = NAN, amm = NAN;
  uint32_t startMs = 0;
  uint32_t gen = 0;
};

Config g_c;  // task-local copy of the config
volatile bool g_reconfigure = false;
volatile bool g_taskStarted = false;
volatile bool g_pause = false;
volatile bool g_paused = false;

WebSocketsClient *g_ws = nullptr;
bool g_wsFirstLoop = false;
bool g_connected = false;
bool g_gone = false;
int g_nodeIdx = 0;
int g_failures = 0;
uint32_t g_backoffS = 2;
uint32_t g_nextAttemptMs = 0;
uint32_t g_attemptStartMs = 0;
uint32_t g_lastMsgMs = 0;
uint32_t g_lastPrimaryMs = 0;
uint32_t g_lastLedgerMs = 0;
uint32_t g_lastRoundMs = 0;
uint32_t g_lastServerInfoMs = 0;
uint32_t g_lastPortfolioMs = 0;
bool g_forceRound = false;
bool g_ledgerPending = false;
bool g_forcePortfolio = false;
bool g_pricePrinted = false;
bool g_loadedOnce = false;
std::string g_pairsId;  // currency/issuer list the pair slots were built for
std::string g_subAddr;
std::string g_walletsId;  // payment address subscribed on the live connection

Pending g_pend[kPendingSlots];
uint32_t g_nextId = 1;
uint32_t g_roundGen = 0;
PairRound g_rounds[CFG_MAX_PAIRS];

bool g_pfActive = false;
uint32_t g_pfGen = 0;
uint32_t g_pfStartMs = 0;
int g_pfWaiting = 0;
bool g_pfBad = false;
double g_pfSum = 0;

uint32_t since(uint32_t t) { return millis() - t; }

bool wantsPortfolio() {
  if (g_c.wallets.empty()) return false;
  for (const std::string &v : g_c.views) {
    if (v == "portfolio") return true;
  }
  return false;
}

std::string pairsId(const Config &c) {
  std::string s;
  for (const PairCfg &p : c.pairs) s += p.currency + "/" + p.issuer + ";";
  return s;
}

String accountsRequest(uint32_t id, const char *command, const std::string &addr) {
  JsonDocument d;
  d["id"] = id;
  d["command"] = command;
  d["accounts"][0] = addr.c_str();
  String s;
  serializeJson(d, s);
  return s;
}

void loadConfig() {
  Config c;
  {
    StateGuard g;
    c = g_cfg;
  }
  g_c = c;
  if (g_c.nodes.empty()) g_nodeIdx = 0;
  else if (g_nodeIdx >= (int)g_c.nodes.size()) g_nodeIdx = 0;
  // Price slots (and their 24h history) restart only when the markets change.
  std::string id = pairsId(g_c);
  bool resetSlots = g_loadedOnce && id != g_pairsId;
  g_pairsId = id;
  bool first = !g_loadedOnce;
  g_loadedOnce = true;
  std::string wid;
  for (const std::string &w : g_c.wallets) wid += w + ";";
  bool walletsChanged = wid != g_walletsId;
  g_walletsId = wid;
  if (!first) g_forceRound = true;
  if (!first && walletsChanged) {
    g_pfActive = false;
    g_forcePortfolio = true;
    {
      StateGuard g;
      g_state.portfolioXrp = 0;
      g_state.portfolioLoaded = false;
    }
  }
  if (resetSlots) {
    int count = (int)g_c.pairs.size();
    if (count > CFG_MAX_PAIRS) count = CFG_MAX_PAIRS;
    {
      StateGuard g;
      g_state.pairCount = count;
      for (int i = 0; i < CFG_MAX_PAIRS; i++) {
        g_state.pairs[i] = PairState();
        if (i < count) g_state.pairs[i].hist.reset(g_c.alertWindowMin);
      }
    }
    for (int i = 0; i < CFG_MAX_PAIRS; i++) g_rounds[i] = PairRound();
    for (int i = 0; i < kPendingSlots; i++) g_pend[i].used = false;
  }
}

bool sendTracked(Kind kind, int idx, uint32_t gen, const std::function<String(uint32_t)> &build);

// Moves the live subscription to the configured payment address.
void syncPaymentSub() {
  if (!g_connected || g_subAddr == g_c.payAddress) return;
  std::string old = g_subAddr;
  std::string now = g_c.payAddress;
  if (!old.empty())
    sendTracked(Kind::Subscribe, 0, 0, [&](uint32_t id) { return accountsRequest(id, "unsubscribe", old); });
  if (!now.empty())
    sendTracked(Kind::Subscribe, 0, 0, [&](uint32_t id) { return accountsRequest(id, "subscribe", now); });
  g_subAddr = now;
}

int allocPending() {
  uint32_t now = millis();
  for (int i = 0; i < kPendingSlots; i++) {
    if (g_pend[i].used && (uint32_t)(now - g_pend[i].sentMs) > kReplyExpiryMs) g_pend[i].used = false;
  }
  for (int i = 0; i < kPendingSlots; i++) {
    if (!g_pend[i].used) return i;
  }
  return -1;
}

// Sends one request; kind/idx/gen are remembered so the reply can be routed.
bool sendTracked(Kind kind, int idx, uint32_t gen, const std::function<String(uint32_t)> &build) {
  if (!g_ws || !g_connected) return false;
  int slot = allocPending();
  if (slot < 0) return false;
  uint32_t id = g_nextId++;
  String json = build(id);
  if (!g_ws->sendTXT(json)) return false;
  Pending &p = g_pend[slot];
  p.used = true;
  p.kind = kind;
  p.idx = (int8_t)idx;
  p.id = id;
  p.gen = gen;
  p.sentMs = millis();
  return true;
}

void setNodeState(bool connected) {
  StateGuard g;
  g_state.nodeConnected = connected;
  if (!connected) {
    g_state.serverState = "";
    g_state.pingMs = 0;
  }
}

void teardown() {
  if (g_ws) {
    g_ws->disconnect();
    delete g_ws;
    g_ws = nullptr;
  }
  g_connected = false;
  g_gone = false;
  g_subAddr.clear();
  for (int i = 0; i < kPendingSlots; i++) g_pend[i].used = false;
  for (int i = 0; i < CFG_MAX_PAIRS; i++) g_rounds[i].active = false;
  g_pfActive = false;
  setNodeState(false);
}

void finishPair(int i) {
  PairRound &r = g_rounds[i];
  r.active = false;
  if (i >= (int)g_c.pairs.size() || i >= CFG_MAX_PAIRS) return;
  double bid = price::clean(r.bid), ask = price::clean(r.ask), amm = price::clean(r.amm);
  price::Mid m = price::computeMid(bid, ask, amm, g_c.priceSource);
  bool havePrice = price::has(bid) || price::has(ask) || price::has(amm);
  if (!havePrice && (r.bad || r.answered == 0)) return;  // nothing trustworthy to publish
  if (g_c.pairs[i].flip) {
    // Token priced in XRP: buying and selling swap sides.
    double was = bid;
    bid = price::invert(ask);
    ask = price::invert(was);
    amm = price::invert(amm);
    m.mid = price::invert(m.mid);
  }

  bool printNow = false;
  int levelDir = 0;
  {
    StateGuard g;
    PairState &p = g_state.pairs[i];
    p.bid = bid;
    p.ask = ask;
    p.amm = amm;
    p.mid = m.mid;
    p.source = m.source;
    p.noOffers = !havePrice;
    if (price::has(m.mid)) {
      uint32_t ms = millis();
      p.updatedMs = ms ? ms : 1;
      uint32_t ns = nowS();
      p.hist.add(m.mid, ns);
      p.pct = p.hist.pct();
      if (p.hist.checkAlert(g_c.alertPct, ns)) {
        p.alertAtS = ns ? ns : 1;
        p.alertPending = (i != g_state.shownPair);
      }
      levelDir = p.level.check(m.mid, g_c.pairs[i].above, g_c.pairs[i].below);
      if (!g_pricePrinted) {
        g_pricePrinted = true;
        printNow = true;
      }
    }
  }
  if (levelDir != 0) notifyLevel(i, levelDir, m.mid);
  if (printNow) {
    String line = "XRPT PRICE ";
    line += g_c.pairs[i].label.c_str();
    line += " ";
    line += String(m.mid, 6);
    serialLine(line);
  }
}

void checkPairDone(int i) {
  PairRound &r = g_rounds[i];
  if (r.active && !r.waitAsk && !r.waitBid && !r.waitAmm) finishPair(i);
}

void startRound() {
  g_lastRoundMs = millis();
  g_forceRound = false;
  g_ledgerPending = false;
  g_roundGen++;
  int n = (int)g_c.pairs.size();
  if (n > CFG_MAX_PAIRS) n = CFG_MAX_PAIRS;
  for (int i = 0; i < n; i++) {
    PairRound &r = g_rounds[i];
    r = PairRound();
    r.active = true;
    r.gen = g_roundGen;
    r.startMs = millis();
    const std::string &cur = g_c.pairs[i].currency;
    const std::string &iss = g_c.pairs[i].issuer;
    r.waitAsk = sendTracked(Kind::Ask, i, r.gen, [&](uint32_t id) { return bookRequest(id, true, cur, iss); });
    r.waitBid = sendTracked(Kind::Bid, i, r.gen, [&](uint32_t id) { return bookRequest(id, false, cur, iss); });
    r.waitAmm = sendTracked(Kind::Amm, i, r.gen, [&](uint32_t id) { return ammRequest(id, cur, iss); });
    if (!r.waitAsk || !r.waitBid || !r.waitAmm) r.bad = true;
    checkPairDone(i);
  }
}

void finishPortfolio() {
  g_pfActive = false;
  if (g_pfBad) return;
  StateGuard g;
  g_state.portfolioXrp = g_pfSum;
  g_state.portfolioLoaded = true;
}

void startPortfolio() {
  g_lastPortfolioMs = millis();
  g_forcePortfolio = false;
  g_pfGen++;
  g_pfActive = true;
  g_pfStartMs = millis();
  g_pfWaiting = 0;
  g_pfBad = false;
  g_pfSum = 0;
  for (const std::string &w : g_c.wallets) {
    bool sent = sendTracked(Kind::Account, 0, g_pfGen, [&](uint32_t id) { return accountRequest(id, w); });
    if (sent) g_pfWaiting++;
    else g_pfBad = true;
  }
  if (g_pfWaiting == 0) finishPortfolio();
}

void handleReply(JsonDocument &d, uint32_t id) {
  Pending pend;
  bool found = false;
  for (int i = 0; i < kPendingSlots; i++) {
    if (g_pend[i].used && g_pend[i].id == id) {
      pend = g_pend[i];
      g_pend[i].used = false;
      found = true;
      break;
    }
  }
  if (!found) return;
  bool ok = replyOk(d);

  switch (pend.kind) {
    case Kind::Subscribe: {
      uint32_t led = d["result"]["ledger_index"] | 0u;
      if (ok && led) {
        StateGuard g;
        g_state.ledger = led;
      }
      break;
    }
    case Kind::ServerInfo: {
      if (!ok) break;
      uint32_t ping = since(pend.sentMs);
      const char *st = d["result"]["info"]["server_state"] | "";
      uint32_t seq = d["result"]["info"]["validated_ledger"]["seq"] | 0u;
      StateGuard g;
      g_state.pingMs = ping;
      g_state.serverState = st;
      if (seq > g_state.ledger) g_state.ledger = seq;
      break;
    }
    case Kind::Ask:
    case Kind::Bid:
    case Kind::Amm: {
      int i = pend.idx;
      if (i < 0 || i >= CFG_MAX_PAIRS) break;
      PairRound &r = g_rounds[i];
      if (!r.active || r.gen != pend.gen) break;
      if (pend.kind == Kind::Ask) {
        r.waitAsk = false;
        if (ok) {
          r.ask = bookPrice(d, true);
          r.answered++;
        } else {
          r.bad = true;
        }
      } else if (pend.kind == Kind::Bid) {
        r.waitBid = false;
        if (ok) {
          r.bid = bookPrice(d, false);
          r.answered++;
        } else {
          r.bad = true;
        }
      } else {
        r.waitAmm = false;
        if (ok) {
          r.amm = ammPrice(d);
          r.answered++;
        } else if (noPoolError(d)) {
          r.answered++;
        } else {
          r.bad = true;
        }
      }
      checkPairDone(i);
      break;
    }
    case Kind::Account: {
      if (!g_pfActive || pend.gen != g_pfGen) break;
      if (ok) {
        double drops = toNum(d["result"]["account_data"]["Balance"]);
        if (drops == drops && !isinf(drops) && drops >= 0) g_pfSum += drops / 1e6;
        else g_pfBad = true;
      } else if (!errorIs(d, "actNotFound")) {
        g_pfBad = true;
      }
      if (g_pfWaiting > 0) g_pfWaiting--;
      if (g_pfWaiting == 0) finishPortfolio();
      break;
    }
    case Kind::None:
      break;
  }
}

void onText(uint8_t *payload, size_t length) {
  g_lastMsgMs = millis();
  JsonDocument d;
  if (!parseReply(payload, length, d)) return;
  const char *type = d["type"] | "";
  if (strcmp(type, "ledgerClosed") == 0) {
    uint32_t led = d["ledger_index"] | 0u;
    g_lastLedgerMs = millis();
    g_ledgerPending = true;
    if (led) {
      StateGuard g;
      g_state.ledger = led;
    }
    return;
  }
  if (strcmp(type, "transaction") == 0) {
    payment::Pay p;
    if (payment::parse(d.as<JsonVariantConst>(), g_c.payAddress, p)) notifyPayment(p);
    return;
  }
  if (d["id"].isNull()) return;
  handleReply(d, d["id"].as<uint32_t>());
}

void onEvent(WStype_t type, uint8_t *payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED: {
      g_connected = true;
      g_lastMsgMs = millis();
      g_lastLedgerMs = millis();
      g_lastServerInfoMs = millis();
      g_lastPortfolioMs = 0;
      g_forceRound = true;
      g_forcePortfolio = true;
      g_failures = 0;
      g_backoffS = 2;
      setNodeState(true);
      g_subAddr = g_c.payAddress;
      sendTracked(Kind::Subscribe, 0, 0, [](uint32_t id) { return subscribeRequest(id, g_c.payAddress); });
      sendTracked(Kind::ServerInfo, 0, 0, [](uint32_t id) { return simpleRequest(id, "server_info"); });
      xlog("node connected %s", g_c.nodes[g_nodeIdx].url.c_str());
      break;
    }
    case WStype_DISCONNECTED:
      g_gone = true;
      break;
    case WStype_TEXT:
      onText(payload, length);
      break;
    default:
      break;
  }
}

void startAttempt() {
  if (g_c.nodes.empty()) {
    g_nextAttemptMs = millis() + 1000;
    return;
  }
  const NodeCfg &node = g_c.nodes[g_nodeIdx];
  NodeUrl nu;
  if (!parseNodeUrl(node.url, nu)) {
    // Treat an unusable URL like a failed attempt.
    g_failures++;
    g_nodeIdx = (g_nodeIdx + 1) % (int)g_c.nodes.size();
    g_nextAttemptMs = millis() + 1000;
    return;
  }
  NodeTls tls = NodeTls::None;
  g_ws = new WebSocketsClient();
  g_ws->onEvent(onEvent);
  beginWs(*g_ws, nu, node.insecure, tls);
  g_wsFirstLoop = true;
  g_connected = false;
  g_gone = false;
  g_attemptStartMs = millis();
  if (g_nodeIdx == 0) g_lastPrimaryMs = millis();
  {
    StateGuard g;
    g_state.nodeUrl = node.url.c_str();
    g_state.tls = tls;
    g_state.nodeConnected = false;
  }
}

// The current attempt or connection is over: pick what to do next.
void handleLoss() {
  bool wasConnected = g_connected;
  teardown();
  uint32_t now = millis();
  int n = (int)g_c.nodes.size();
  if (n == 0) {
    g_nextAttemptMs = now + 1000;
    return;
  }
  if (wasConnected) {
    // A working link dropped: prefer the primary node again.
    g_failures = 0;
    g_nodeIdx = 0;
    g_nextAttemptMs = now;
    return;
  }
  g_failures++;
  g_nodeIdx = (g_nodeIdx + 1) % n;
  if (g_failures >= n) {
    g_failures = 0;
    g_nextAttemptMs = now + g_backoffS * 1000UL;
    g_backoffS = g_backoffS * 2;
    if (g_backoffS > 60) g_backoffS = 60;
  } else {
    g_nextAttemptMs = now;
  }
}

void tick() {
  uint32_t now = millis();

  // Expire unanswered pair rounds and portfolio fetches.
  for (int i = 0; i < CFG_MAX_PAIRS; i++) {
    PairRound &r = g_rounds[i];
    if (r.active && (uint32_t)(now - r.startMs) > kReplyExpiryMs) {
      if (r.waitAsk || r.waitBid || r.waitAmm) r.bad = true;
      r.waitAsk = r.waitBid = r.waitAmm = false;
      finishPair(i);
    }
  }
  if (g_pfActive && (uint32_t)(now - g_pfStartMs) > kReplyExpiryMs) {
    g_pfBad = true;
    g_pfActive = false;
  }

  uint32_t minMs = (uint32_t)(g_c.minRefreshS > 0 ? g_c.minRefreshS : 4) * 1000UL;
  bool round = false;
  if (g_forceRound) round = true;
  else if (g_ledgerPending && (uint32_t)(now - g_lastRoundMs) >= minMs) round = true;
  else if ((uint32_t)(now - g_lastLedgerMs) > kNoLedgerMs && (uint32_t)(now - g_lastRoundMs) >= kNoLedgerRoundMs)
    round = true;
  if (round) startRound();

  if (wantsPortfolio()) {
    if (!g_pfActive && (g_forcePortfolio || (uint32_t)(now - g_lastPortfolioMs) >= kPortfolioEveryMs)) startPortfolio();
  }

  if ((uint32_t)(now - g_lastServerInfoMs) >= kServerInfoEveryMs) {
    g_lastServerInfoMs = now;
    sendTracked(Kind::ServerInfo, 0, 0, [](uint32_t id) { return simpleRequest(id, "server_info"); });
  }
}

void clientTask(void *) {
  loadConfig();
  for (;;) {
    if (g_reconfigure) {
      g_reconfigure = false;
      loadConfig();
      syncPaymentSub();
    }
    bool run;
    {
      StateGuard g;
      run = g_state.mode == Mode::Run;
    }
    // A receive-only ticker takes its prices from the mesh and talks to no node.
    bool pause = g_pause;
    if (pause || !run || !WiFi.isConnected() || stateReceiveOnly()) {
      if (g_ws) teardown();
      g_paused = pause;
      g_nextAttemptMs = 0;
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }

    uint32_t now = millis();
    if (!g_ws) {
      if (g_nextAttemptMs != 0 && (int32_t)(now - g_nextAttemptMs) < 0) {
        vTaskDelay(pdMS_TO_TICKS(50));
        continue;
      }
      startAttempt();
      if (!g_ws) {
        vTaskDelay(pdMS_TO_TICKS(50));
        continue;
      }
    }

    g_ws->loop();
    if (g_wsFirstLoop) {
      g_wsFirstLoop = false;
      g_ws->setReconnectInterval(kReconnectOff);
    }

    now = millis();
    if (g_gone) {
      handleLoss();
    } else if (!g_connected) {
      if ((uint32_t)(now - g_attemptStartMs) > kConnectTimeoutMs) handleLoss();
    } else if ((uint32_t)(now - g_lastMsgMs) > kSilenceMs) {
      handleLoss();
    } else if (g_nodeIdx != 0 && (uint32_t)(now - g_lastPrimaryMs) >= kPrimaryRetryMs) {
      // Leave the fallback node and try the primary again; failure moves on to the next node.
      g_lastPrimaryMs = now;
      teardown();
      g_nodeIdx = 0;
      g_failures = 0;
      g_nextAttemptMs = now;
    } else {
      tick();
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// ---------------------------------------------------------------------------------------------
// Short-lived synchronous connection for the test helpers
// ---------------------------------------------------------------------------------------------

class SyncWs {
 public:
  WebSocketsClient ws;
  volatile bool connected = false;
  volatile bool gone = false;
  volatile bool badMsg = false;
  std::function<void(JsonDocument &)> onDoc;

  void start(const NodeUrl &nu, bool insecure) {
    NodeTls tls;
    ws.onEvent([this](WStype_t type, uint8_t *payload, size_t length) {
      if (type == WStype_CONNECTED) {
        connected = true;
      } else if (type == WStype_DISCONNECTED) {
        gone = true;
      } else if (type == WStype_TEXT) {
        JsonDocument d;
        if (!parseReply(payload, length, d)) {
          badMsg = true;
          return;
        }
        if (onDoc) onDoc(d);
      }
    });
    beginWs(ws, nu, insecure, tls);
    first_ = true;
  }

  void pump() {
    ws.loop();
    if (first_) {
      first_ = false;
      ws.setReconnectInterval(kReconnectOff);
    }
    delay(5);
  }

  bool send(const String &json) {
    String copy = json;
    return ws.sendTXT(copy);
  }

  void close() { ws.disconnect(); }

 private:
  bool first_ = false;
};

void failResult(JsonDocument &r, const char *msg) {
  r.clear();
  r["ok"] = false;
  r["msg"] = msg;
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------------------------

void xrplBegin() {
  if (g_taskStarted) return;
  g_taskStarted = true;
  xTaskCreatePinnedToCore(clientTask, "xrpl", 12288, nullptr, 2, nullptr, 0);
}

void xrplPause(bool pause) {
  g_paused = false;
  g_pause = pause;
  // The task may be in the middle of connecting, which can take several seconds.
  for (int i = 0; pause && g_taskStarted && !g_paused && i < 300; i++) vTaskDelay(pdMS_TO_TICKS(50));
}

void xrplReconfigure() { g_reconfigure = true; }

void xrplTestNode(const String &url, bool insecure, JsonDocument &result) {
  result.clear();
  NodeUrl nu;
  if (!parseNodeUrl(std::string(url.c_str()), nu)) {
    failResult(result, "Node must look like ws://host:port/ or wss://host:port/");
    return;
  }
  if (!nu.tls) insecure = false;

  uint32_t t0 = millis();
  SyncWs c;
  JsonDocument reply;
  bool replied = false;
  c.onDoc = [&](JsonDocument &d) {
    if (!d["id"].isNull()) {
      reply = d;
      replied = true;
    }
  };
  c.start(nu, insecure);
  bool sent = false;
  while ((uint32_t)(millis() - t0) < kTestTimeoutMs && !replied && !c.badMsg) {
    c.pump();
    if (c.connected && !sent) sent = c.send(simpleRequest(1, "server_info"));
    if (c.gone && !c.connected) break;
  }
  uint32_t ms = millis() - t0;
  bool connected = c.connected;
  bool gone = c.gone;
  bool bad = c.badMsg;
  c.close();

  if (replied) {
    const char *state = reply["result"]["info"]["server_state"] | "";
    if (!healthyState(state)) {
      failResult(result, "Not an XRPL node");
      return;
    }
    result["ok"] = true;
    result["ms"] = ms;
    result["server_state"] = state;
    result["build"] = reply["result"]["info"]["build_version"] | "";
    result["ledger"] = reply["result"]["info"]["validated_ledger"]["seq"] | 0u;
    return;
  }
  if (bad) {
    failResult(result, "Not an XRPL node");
    return;
  }
  if (!connected) {
    if (nu.tls) failResult(result, "TLS failed");
    else if (gone) failResult(result, "Not an XRPL node");
    else failResult(result, "Timed out after 8 s");
    return;
  }
  failResult(result, "Timed out after 8 s");
}

void xrplTestPair(const String &currencyIn, const String &issuerIn, JsonDocument &result) {
  result.clear();
  String url;
  bool online = false;
  bool insecure = false;
  {
    StateGuard g;
    online = g_state.nodeConnected;
    url = g_state.nodeUrl;
    for (const NodeCfg &n : g_cfg.nodes) {
      if (n.url == url.c_str()) insecure = n.insecure;
    }
  }
  if (!online) {
    failResult(result, "Node offline");
    return;
  }
  std::string cur;
  if (!currency::normalize(std::string(currencyIn.c_str()), cur)) {
    failResult(result, "Currency must be a 3-character code, a 4-20 character name, or 40 hex characters");
    return;
  }
  std::string iss(issuerIn.c_str());
  if (!currency::isValidAddress(iss)) {
    failResult(result, "Issuer is not a valid XRPL address");
    return;
  }
  NodeUrl nu;
  if (!parseNodeUrl(std::string(url.c_str()), nu)) {
    failResult(result, "Node offline");
    return;
  }
  if (!nu.tls) insecure = false;

  uint32_t t0 = millis();
  SyncWs c;
  double ask = NAN, bid = NAN, amm = NAN;
  bool gotAsk = false, gotBid = false, gotAmm = false;
  bool anyError = false;
  c.onDoc = [&](JsonDocument &d) {
    if (d["id"].isNull()) return;
    uint32_t id = d["id"].as<uint32_t>();
    bool ok = replyOk(d);
    if (id == 1) {
      gotAsk = true;
      if (ok) ask = bookPrice(d, true);
      else anyError = true;
    } else if (id == 2) {
      gotBid = true;
      if (ok) bid = bookPrice(d, false);
      else anyError = true;
    } else if (id == 3) {
      gotAmm = true;
      if (ok) amm = ammPrice(d);
      else if (!noPoolError(d)) anyError = true;
    }
  };
  c.start(nu, insecure);
  bool sent = false;
  while ((uint32_t)(millis() - t0) < kTestTimeoutMs && !(gotAsk && gotBid && gotAmm)) {
    c.pump();
    if (c.connected && !sent) {
      sent = true;
      c.send(bookRequest(1, true, cur, iss));
      c.send(bookRequest(2, false, cur, iss));
      c.send(ammRequest(3, cur, iss));
    }
    if (c.gone && !c.connected) break;
  }
  c.close();

  bid = price::clean(bid);
  ask = price::clean(ask);
  amm = price::clean(amm);
  bool have = price::has(bid) || price::has(ask) || price::has(amm);
  if (!have) {
    if (!(gotAsk && gotBid && gotAmm) || anyError) {
      if (!c.connected) failResult(result, "Node offline");
      else failResult(result, "Timed out after 8 s");
    } else {
      failResult(result, "No offers or AMM pool for this pair");
    }
    return;
  }
  result["ok"] = true;
  if (price::has(bid)) result["bid"] = bid;
  else result["bid"] = nullptr;
  if (price::has(ask)) result["ask"] = ask;
  else result["ask"] = nullptr;
  if (price::has(amm)) result["amm"] = amm;
  else result["amm"] = nullptr;
}
