// XRP Ticker display node for the Heltec Mesh Node T114. Receive only: it listens on one
// private Meshtastic channel for ticker data frames from a Source ticker and draws them on
// the color screen. It never transmits.
//
// USB serial (115200), one command per line, answers start with "XRPT ":
//   XRPT INFO              -> XRPT INFO {json}
//   XRPT SET url <link>    -> XRPT OK | XRPT ERR <reason>   (empty link clears it)
//   XRPT SET flip 0|1      -> XRPT OK
//   XRPT DFU               -> reboots into the UF2 bootloader (USB drive for a new .uf2)
//   XRPT REBOOT
// Button: tap for the next screen or to close an alert; hold 1 s for the next pair; hold 5 s
// to flip the screen.
#include <Adafruit_LittleFS.h>
#include <Arduino.h>
#include <InternalFileSystem.h>
#include <RadioLib.h>
#include <SPI.h>
#include <math.h>

#include "../mesh_proto.h"
#include "../ticker_frame.h"
#include "screen.h"

using namespace Adafruit_LittleFS_Namespace;

namespace {

const char *kCfgPath = "/xrpt.cfg";
const uint32_t kAlertMs = 30000;
const uint32_t kRedrawMs = 5000;
const size_t kSparkMax = 288;  // 24 h at one frame per 5 min
// An SX1262 left in continuous receive can stick at low gain, for example after very strong
// signals next to the ticker, and then miss weaker packets until it is restarted.
const uint32_t kRadioRefreshMs = 60000;
const uint32_t kRadioBusyMaxMs = 10000;  // longest wait for a packet that is still arriving

struct Cfg {
  std::string url;
  bool flip = false;
} g_cfg;

Module *g_mod = new Module(LORA_CS, LORA_DIO1, LORA_RESET, LORA_BUSY, SPI);
SX1262 g_radio = g_mod;
uint32_t g_radioAtMs = 0;  // last time the radio was (re)started
volatile bool g_rxFlag = false;
bool g_radioUp = false;
mesh::Link g_link;

Model g_m;
uint32_t g_stateAtMs = 0;
uint32_t g_listenAtMs = 0;  // when the radio came up, for the wait timer
uint32_t g_alertUntilMs = 0;
bool g_dirty = true;
uint32_t g_drawnAtMs = 0;

struct Hist {
  std::string label;
  std::vector<float> v;
};
std::vector<Hist> g_hist;

// Recently seen (from, id) pairs: relayed copies of one packet arrive more than once.
uint64_t g_seen[16];
int g_seenPos = 0;

uint32_t g_rxCount = 0, g_rxOurs = 0;
std::string g_lastText;

void xlog(const String &s) { Serial.println("XRPT LOG " + s); }

void onRx() { g_rxFlag = true; }

// ---------- config in internal flash ----------

void cfgLoad() {
  File f(InternalFS);
  if (!f.open(kCfgPath, FILE_O_READ)) return;
  String all;
  while (f.available()) all += (char)f.read();
  f.close();
  int nl = all.indexOf('\n');
  String url = nl < 0 ? all : all.substring(0, nl);
  String rest = nl < 0 ? "" : all.substring(nl + 1);
  url.trim();
  rest.trim();
  g_cfg.url = url.c_str();
  g_cfg.flip = rest == "flip=1";
}

void cfgSave() {
  InternalFS.remove(kCfgPath);
  File f(InternalFS);
  if (!f.open(kCfgPath, FILE_O_WRITE)) {
    xlog("config save failed");
    return;
  }
  std::string s = g_cfg.url + "\n" + (g_cfg.flip ? "flip=1" : "flip=0") + "\n";
  f.write(s.data(), s.size());
  f.close();
}

// ---------- radio ----------

// Resets the radio chip and puts it in receive. Returns a RadioLib error code.
int radioStart() {
  const mesh::Radio &r = g_link.radio;
  // Power is irrelevant (this node never transmits); sync word 0x2B and preamble 16 are
  // Meshtastic's. TCXO 1.8 V on DIO3, DIO2 drives the RF switch.
  g_radioAtMs = millis();
  int rc = g_radio.begin(r.freqMHz, r.bwKHz, r.sf, r.cr, 0x2B, 10, 16, 1.8f, false);
  if (rc == RADIOLIB_ERR_NONE) rc = g_radio.setDio2AsRfSwitch(true);
  if (rc == RADIOLIB_ERR_NONE) rc = g_radio.setCRC(2);
  if (rc == RADIOLIB_ERR_NONE) rc = g_radio.setRxBoostedGainMode(true);
  if (rc == RADIOLIB_ERR_NONE) {
    // Set register 0x8B5 bit 0: a receive sensitivity setting for the SX1262 that is not in the
    // Semtech datasheet but is widely used with Heltec boards.
    if (g_mod->SPIsetRegValue(0x8B5, 0x01, 0, 0) != RADIOLIB_ERR_NONE) xlog("rx patch failed");
    g_radio.setPacketReceivedAction(onRx);
    rc = g_radio.startReceive();
  }
  return rc;
}

// Restarts the receiver now and then, but not in the middle of a packet.
void refreshRadio() {
  if (!g_radioUp || g_rxFlag) return;
  uint32_t age = millis() - g_radioAtMs;
  if (age < kRadioRefreshMs) return;
  if ((g_radio.getIrqFlags() & RADIOLIB_SX126X_IRQ_HEADER_VALID) && age < kRadioRefreshMs + kRadioBusyMaxMs) return;
  int rc = radioStart();
  if (rc != RADIOLIB_ERR_NONE) xlog("radio restart failed " + String(rc));  // tried again in a minute
}

void radioApply() {
  g_radioUp = false;
  g_m.state = tf::State();
  if (g_cfg.url.empty()) {
    g_radio.sleep();
    g_m.mode = Model::NoLink;
    g_dirty = true;
    return;
  }
  std::string err;
  if (!mesh::parseShareUrl(g_cfg.url, g_link, err)) {
    g_m.mode = Model::BadLink;
    g_m.status = err.size() > 34 ? err.substr(0, 34) : err;
    g_dirty = true;
    return;
  }
  const mesh::Radio &r = g_link.radio;
  int rc = radioStart();
  if (rc != RADIOLIB_ERR_NONE) {
    g_m.mode = Model::BadLink;
    g_m.status = "LoRa radio error " + std::to_string(rc);
    g_dirty = true;
    return;
  }
  g_radioUp = true;
  char b[48];
  snprintf(b, sizeof(b), "%.3f MHz  %s", (double)r.freqMHz, g_link.ch.name.c_str());
  g_m.radioText = b;
  g_m.mode = Model::Listening;
  g_listenAtMs = millis();
  g_dirty = true;
  xlog(String("listening ") + b + " " + r.presetName.c_str());
}

bool seen(uint32_t from, uint32_t id) {
  uint64_t k = ((uint64_t)from << 32) | id;
  for (uint64_t s : g_seen)
    if (s == k) return true;
  g_seen[g_seenPos] = k;
  g_seenPos = (g_seenPos + 1) % 16;
  return false;
}

void addHistory(const tf::State &s) {
  for (const tf::Pair &p : s.pairs) {
    Hist *h = nullptr;
    for (Hist &x : g_hist)
      if (x.label == p.label) h = &x;
    if (!h) {
      if (g_hist.size() >= tf::kMaxPairs) g_hist.erase(g_hist.begin());
      g_hist.push_back(Hist{p.label, {}});
      h = &g_hist.back();
    }
    h->v.push_back(p.mid);
    if (h->v.size() > kSparkMax) h->v.erase(h->v.begin());
  }
}

void handleFrame(const uint8_t *buf, size_t len) {
  g_rxCount++;
  mesh::RxPacket p;
  if (!mesh::decodePacket(buf, len, g_link.ch, p)) return;
  if (seen(p.from, p.id)) return;
  g_rxOurs++;
  if (p.portnum == mesh::kPortText) {
    g_lastText.assign(p.payload.begin(), p.payload.end());
    return;
  }
  if (p.portnum != tf::kPort) return;
  tf::State st;
  tf::Alert al;
  switch (tf::decode(p.payload.data(), p.payload.size(), st, al)) {
    case tf::kState:
      if (st.pairs.empty()) return;
      g_m.state = st;
      g_stateAtMs = millis();
      g_m.mode = Model::Price;
      g_m.rssi = (int)lroundf(g_radio.getRSSI());
      g_m.snr = g_radio.getSNR();
      addHistory(st);
      g_dirty = true;
      xlog("state from !" + String(p.from, HEX) + " " + String(st.pairs.size()) + " pairs");
      break;
    case tf::kAlert:
      g_m.alert = al;
      g_m.alertOn = true;
      g_alertUntilMs = millis() + kAlertMs;
      g_dirty = true;
      digitalWrite(PIN_LED1, LOW);
      xlog(String("alert ") + al.big.c_str());
      break;
    default:
      break;
  }
}

void pollRadio() {
  if (!g_radioUp || !g_rxFlag) return;
  g_rxFlag = false;
  uint8_t buf[256];
  size_t len = g_radio.getPacketLength();
  int rc = len > 0 && len <= sizeof(buf) ? g_radio.readData(buf, len) : RADIOLIB_ERR_PACKET_TOO_LONG;
  if (rc == RADIOLIB_ERR_NONE) handleFrame(buf, len);
  g_radio.startReceive();
}

// ---------- serial commands ----------

std::string jsonEsc(const std::string &s) {
  std::string o;
  for (char c : s) {
    if (c == '"' || c == '\\') o += '\\';
    if ((unsigned char)c >= 0x20) o += c;
  }
  return o;
}

void info() {
  char b[352];
  snprintf(b, sizeof(b),
           "XRPT INFO {\"fw\":\"%s\",\"board\":\"t114\",\"role\":\"display\",\"link\":%s,\"radio\":\"%s\","
           "\"batt_v\":%.2f,\"flip\":%s,\"rx\":%lu,\"ours\":%lu,\"pairs\":%u,\"age_s\":%ld,\"rssi\":%d,\"last_text\":\"%s\"}",
           FW_VERSION, g_cfg.url.empty() ? "false" : "true", jsonEsc(g_m.radioText).c_str(), (double)g_m.battV,
           g_cfg.flip ? "true" : "false", (unsigned long)g_rxCount, (unsigned long)g_rxOurs,
           (unsigned)g_m.state.pairs.size(), g_stateAtMs ? (long)((millis() - g_stateAtMs) / 1000) : -1L, g_m.rssi,
           jsonEsc(g_lastText.substr(0, 120)).c_str());
  Serial.println(b);
}

void command(String line) {
  line.trim();
  if (!line.startsWith("XRPT ")) return;
  String c = line.substring(5);
  if (c == "INFO") {
    info();
  } else if (c.startsWith("SET url")) {
    String v = c.substring(7);
    v.trim();
    if (v.length()) {
      mesh::Link l;
      std::string err;
      if (!mesh::parseShareUrl(v.c_str(), l, err)) {
        Serial.println(String("XRPT ERR ") + err.c_str());
        return;
      }
    }
    g_cfg.url = v.c_str();
    cfgSave();
    radioApply();
    Serial.println("XRPT OK");
  } else if (c.startsWith("SET flip ")) {
    g_cfg.flip = c.endsWith("1");
    cfgSave();
    screenFlip(g_cfg.flip);
    g_dirty = true;
    Serial.println("XRPT OK");
  } else if (c == "DFU") {
    Serial.println("XRPT OK");
    delay(100);
    enterUf2Dfu();
  } else if (c == "REBOOT") {
    Serial.println("XRPT OK");
    delay(100);
    NVIC_SystemReset();
  } else {
    Serial.println("XRPT ERR unknown command");
  }
}

void pollSerial() {
  static String buf;
  while (Serial.available()) {
    char ch = (char)Serial.read();
    if (ch == '\n' || ch == '\r') {
      if (buf.length()) command(buf);
      buf = "";
    } else if (buf.length() < 600) {
      buf += ch;
    }
  }
}

// ---------- button ----------

void pollButton() {
  static bool down = false, flipped = false;
  static uint32_t downAt = 0;
  bool now = digitalRead(PIN_BUTTON1) == LOW;
  if (now && !down) {
    down = true;
    flipped = false;
    downAt = millis();
  } else if (now && down && !flipped && millis() - downAt > 5000) {
    flipped = true;  // fires while held, so the screen turns as you hold
    g_cfg.flip = !g_cfg.flip;
    cfgSave();
    screenFlip(g_cfg.flip);
    g_dirty = true;
  } else if (!now && down) {
    down = false;
    uint32_t held = millis() - downAt;
    if (flipped || held < 30) return;  // flip already done, or contact bounce
    if (g_m.alertOn) {
      g_m.alertOn = false;
      digitalWrite(PIN_LED1, HIGH);
    } else if (held >= 1000) {
      if (!g_m.state.pairs.empty()) g_m.shown = (g_m.shown + 1) % (int)g_m.state.pairs.size();
    } else {
      g_m.view = (Model::View)((g_m.view + 1) % Model::kViews);
    }
    g_dirty = true;
  }
}

void refreshModel() {
  uint32_t now = millis();
  if (g_m.alertOn && (int32_t)(now - g_alertUntilMs) >= 0) {
    g_m.alertOn = false;
    digitalWrite(PIN_LED1, HIGH);
    g_dirty = true;
  }
  if (g_m.mode == Model::Listening) {
    uint32_t s = (now - g_listenAtMs) / 1000;
    if (s != g_m.listenS) g_dirty = true;  // the wait timer ticks once a second
    g_m.listenS = s;
  }
  if (g_m.mode == Model::Price) {
    g_m.ageS = (now - g_stateAtMs) / 1000;
    uint32_t every = g_m.state.everyMin ? g_m.state.everyMin : 5;
    uint32_t staleS = every * 3 * 60;
    if (staleS < 15 * 60) staleS = 15 * 60;
    bool stale = g_m.ageS > staleS;
    if (stale != g_m.stale) g_dirty = true;
    g_m.stale = stale;
    g_m.rxCount = g_rxOurs;
    if (g_m.shown >= (int)g_m.state.pairs.size()) g_m.shown = 0;
    g_m.spark.clear();
    const std::string &label = g_m.state.pairs[g_m.shown].label;
    for (const Hist &h : g_hist)
      if (h.label == label) g_m.spark = h.v;
  }
}

// Battery: AIN2 (P0.04) behind a divider, enabled by P0.06 high. 3.0 V reference, 12 bits.
const uint32_t kBattEveryMs = 30000;
uint32_t g_battAtMs = 0;

int battPercent(float v) {
  static const float vt[] = {3.30f, 3.60f, 3.70f, 3.75f, 3.80f, 3.90f, 4.00f, 4.10f, 4.15f};
  static const int pc[] = {0, 10, 25, 40, 50, 65, 80, 95, 100};
  const int n = sizeof(vt) / sizeof(vt[0]);
  if (v <= vt[0]) return 0;
  if (v >= vt[n - 1]) return 100;
  for (int i = 1; i < n; i++)
    if (v <= vt[i]) return pc[i - 1] + (int)lroundf((v - vt[i - 1]) / (vt[i] - vt[i - 1]) * (pc[i] - pc[i - 1]));
  return 100;
}

void pollBattery() {
  uint32_t now = millis();
  if (g_battAtMs && now - g_battAtMs < kBattEveryMs) return;
  g_battAtMs = now ? now : 1;
  digitalWrite(PIN_VBAT_CTRL, HIGH);
  delay(10);
  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) sum += analogRead(PIN_A0);
  digitalWrite(PIN_VBAT_CTRL, LOW);
  float v = (sum / 16.0f) / 4096.0f * 3.0f * 4.916f;
  bool ok = v >= 2.5f && v <= 4.5f;
  g_m.battV = ok ? v : 0;
  g_m.battPct = ok ? battPercent(v) : -1;
}

}  // namespace

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BUTTON1, INPUT_PULLUP);
  pinMode(PIN_VBAT_CTRL, OUTPUT);
  digitalWrite(PIN_VBAT_CTRL, LOW);
  analogReference(AR_INTERNAL_3_0);
  analogReadResolution(12);
  InternalFS.begin();
  cfgLoad();
  screenBegin(g_cfg.flip);
  SPI.begin();
  radioApply();
  xlog(String("XRP Ticker display node ") + FW_VERSION);
}

void loop() {
  pollSerial();
  pollRadio();
  refreshRadio();
  pollButton();
  pollBattery();
  refreshModel();
  uint32_t now = millis();
  if (g_dirty || now - g_drawnAtMs > kRedrawMs) {
    screenDraw(g_m);
    g_dirty = false;
    g_drawnAtMs = now;
  }
  delay(5);
}
