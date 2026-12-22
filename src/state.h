// Shared runtime state: one snapshot struct guarded by one mutex, plus the live config.
// Writers: net (mode, wifi, setup), xrpl_client (node, pairs, portfolio),
// display_ui (view, inverted, brightness, shown pair). Everyone else reads.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

#include "config_schema.h"
#include "price_engine.h"

enum class Mode : uint8_t { Connecting, Run, Setup };
enum class NodeTls : uint8_t { None, Unverified, Verified };

struct PairState {
  double bid = NAN, ask = NAN, amm = NAN, mid = NAN;
  price::Source source = price::Source::None;
  double pct = NAN;          // change over the alert window
  uint32_t updatedMs = 0;    // millis() of the last price, 0 = never
  bool noOffers = false;     // last round found no book and no AMM
  price::PairHistory hist;   // alert ring + 24h chart
  bool alertPending = false; // alert fired while not on screen: toast when shown within the window
  uint32_t alertAtS = 0;     // nowS() when the alert fired
  price::LevelWatch level;   // above/below price level alerts
};

// Receive-only mode: what the sender's state frame says about a pair (the local pair
// settings are not used).
struct RxPair {
  std::string label, symbol;
  int decimals = 4;
  int hours = 0;          // span of the sender's change figure, 0 = none
  float hi = 0, lo = 0;   // 0 = no range sent
};

struct Snapshot {
  RxPair rx[CFG_MAX_PAIRS];
  uint8_t rxEveryMin = 0;   // the sender's feed interval
  uint32_t rxAtS = 0;       // nowS() of the last state frame, 0 = none yet
  Mode mode = Mode::Connecting;
  bool setupManual = false;  // SETUP entered by button or action
  bool firstSetup = false;   // no Wi-Fi configured yet (no auth needed)
  String wifiSsid, ip;
  int rssi = 0;
  String apSsid, apPin;      // set only in SETUP

  String nodeUrl, serverState;
  NodeTls tls = NodeTls::None;
  bool nodeConnected = false;
  uint32_t ledger = 0, pingMs = 0;

  int pairCount = 0;
  PairState pairs[CFG_MAX_PAIRS];
  int shownPair = 0;

  double portfolioXrp = 0;
  bool portfolioLoaded = false;

  String view = "ticker";
  bool inverted = false;     // alert flash in progress
  bool overlayOn = false;    // bold alert overlay on screen (payment or price level)
  String overlayTitle, overlayBig, overlaySub;
  int overlayQueued = 0;     // more alerts waiting behind the one shown
  uint8_t brightness = 255;  // effective (night mode applied)
};

extern Snapshot g_state;
extern JsonDocument g_cfgDoc;  // validated config document (guarded by the state mutex)
extern Config g_cfg;           // typed copy of g_cfgDoc (guarded by the state mutex)

// True when this boot runs as a receive-only ticker. Changing the role restarts the ticker,
// so the answer is fixed from stateInit() on.
bool stateReceiveOnly();
// Number of pairs that can be shown, and the label of one. Take the state lock first.
int statePairCount();
String statePairLabel(int idx);

void stateInit();  // creates the mutex; loads config via configLoad(); fills g_cfg and pair slots
void stateLock();
void stateUnlock();
struct StateGuard {
  StateGuard() { stateLock(); }
  ~StateGuard() { stateUnlock(); }
};

inline uint32_t nowS() { return millis() / 1000; }

// Builds the /api/state JSON (and XRPT STATE) from the snapshot. Takes the lock itself.
String stateJson();

// Reboot after delayMs (lets the HTTP or serial reply flush). Checked by stateLoop().
void scheduleReboot(uint32_t delayMs);
void stateLoop();
const char *resetReasonName();
