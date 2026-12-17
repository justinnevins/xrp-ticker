// Meshtastic broadcast over the Heltec V3's SX1262. See mesh.h, mesh_proto.h and ticker_frame.h.
#include "mesh.h"

#include <RadioLib.h>
#include <SPI.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <math.h>

#include "board.h"
#include "mesh_proto.h"
#include "net.h"
#include "serial_cmd.h"
#include "state.h"
#include "ticker_frame.h"

namespace {

// Heltec WiFi LoRa 32 V3: SX1262 wiring.
const int kPinNss = 8, kPinDio1 = 14, kPinRst = 12, kPinBusy = 13;
const int kPinSck = 9, kPinMiso = 11, kPinMosi = 10;
const float kTcxoV = 1.8f;
const int kMaxPowerDbm = 22;

const uint32_t kFirstPriceS = 60;            // after the channel comes up
const uint32_t kNodeInfoEveryS = 3 * 3600;
const uint32_t kNodeInfoFirstS = 10;

// Queued sends. A Text message goes out as a text line; an Alert as a ticker data frame.
struct Msg {
  enum Kind : uint8_t { Text, Alert } kind = Text;
  char text[mesh::kMaxText + 1];
  char big[tf::kMaxText + 1];
  char sub[tf::kMaxText + 1];
};

QueueHandle_t g_q = nullptr;
SX1262 g_radio = new Module(kPinNss, kPinDio1, kPinRst, kPinBusy);
SemaphoreHandle_t g_stMx = nullptr;

// Status for /api/state (guarded by g_stMx).
struct Status {
  bool on = false, ok = false;
  String msg, last;
  float freq = 0;
  uint32_t sent = 0, lastS = 0;
} g_st;

uint32_t g_nodeNum = 0;
bool g_radioInit = false;

void setStatus(bool on, bool ok, const String &msg, float freq) {
  xSemaphoreTake(g_stMx, portMAX_DELAY);
  g_st.on = on;
  g_st.ok = ok;
  g_st.msg = msg;
  g_st.freq = freq;
  xSemaphoreGive(g_stMx);
}

bool radioUp(const mesh::Radio &r, String &err) {
  static bool spiOn = false;
  if (!spiOn) {
#ifdef XRPT_BOARD_V4
    // Power the LoRa front end before the radio starts.
    pinMode(PIN_FEM_POWER, OUTPUT);
    digitalWrite(PIN_FEM_POWER, HIGH);
    pinMode(PIN_FEM_CSD, OUTPUT);
    digitalWrite(PIN_FEM_CSD, HIGH);
    pinMode(PIN_FEM_CPS, OUTPUT);
    digitalWrite(PIN_FEM_CPS, HIGH);
    pinMode(PIN_FEM_CTX, OUTPUT);
    digitalWrite(PIN_FEM_CTX, LOW);
    delay(2);
#endif
    SPI.begin(kPinSck, kPinMiso, kPinMosi, kPinNss);
    spiOn = true;
  }
  int chipDbm = r.powerDbm;
#ifdef XRPT_BOARD_V4
  // The PA adds about FEM_GAIN_DB, so drive the chip lower to radiate about r.powerDbm.
  chipDbm -= FEM_GAIN_DB;
  if (chipDbm < -9) chipDbm = -9;
#endif
  int rc = g_radio.begin(r.freqMHz, r.bwKHz, r.sf, r.cr, 0x2B, chipDbm, 16, kTcxoV, false);
  if (rc == RADIOLIB_ERR_NONE) rc = g_radio.setDio2AsRfSwitch(true);
  if (rc == RADIOLIB_ERR_NONE) rc = g_radio.setCurrentLimit(140);
  if (rc == RADIOLIB_ERR_NONE) rc = g_radio.setCRC(2);
  if (rc != RADIOLIB_ERR_NONE) {
    err = "LoRa radio error " + String(rc);
    return false;
  }
  g_radioInit = true;
  g_radio.sleep();
  return true;
}

// Sends one frame. Returns true on success and records it.
bool sendFrame(const std::vector<uint8_t> &f, const String &what) {
  int rc = g_radio.transmit(f.data(), f.size());
  g_radio.sleep();
  if (rc != RADIOLIB_ERR_NONE) {
    xlog("mesh tx error %d", rc);
    xSemaphoreTake(g_stMx, portMAX_DELAY);
    g_st.ok = false;
    g_st.msg = "Send failed (radio error " + String(rc) + ")";
    xSemaphoreGive(g_stMx);
    return false;
  }
  xSemaphoreTake(g_stMx, portMAX_DELAY);
  g_st.ok = true;
  g_st.msg = "";
  g_st.sent++;
  g_st.lastS = nowS();
  if (what.length()) g_st.last = what;
  xSemaphoreGive(g_stMx);
  return true;
}

uint32_t packetId() {
  uint32_t id;
  do id = esp_random();
  while (id == 0);
  return id;
}

uint16_t g_seq = 0;

uint32_t unixNow() { return netTimeValid() ? (uint32_t)time(nullptr) : 0; }

// Quotes for the live pairs; empty while no pair has a price.
std::vector<mesh::Quote> buildQuotes() {
  std::vector<mesh::Quote> qs;
  StateGuard g;
  for (int i = 0; i < g_state.pairCount && i < (int)g_cfg.pairs.size(); i++) {
    const PairState &ps = g_state.pairs[i];
    const PairCfg &pc = g_cfg.pairs[i];
    if (!price::has(ps.mid)) continue;
    mesh::Quote q;
    q.label = pc.label;
    q.mid = ps.mid;
    q.decimals = pc.decimals;
    q.symbol = pc.symbol;
    int n = ps.hist.chartCount();
    if (n >= 60) {
      float first = ps.hist.chartAt(0);
      if (first > 0) {
        q.changePct = (ps.mid - first) / first * 100.0;
        q.hours = n >= 1440 ? 24 : n / 60;
      }
      float lo, hi;
      if (ps.hist.chartRange(lo, hi)) {
        q.lo = lo;
        q.hi = hi;
      }
    }
    qs.push_back(q);
  }
  return qs;
}

std::vector<uint8_t> stateFrame(const std::vector<mesh::Quote> &qs, int everyMin) {
  tf::State st;
  st.time = unixNow();
  st.seq = ++g_seq;
  st.everyMin = (uint8_t)everyMin;
  for (const mesh::Quote &q : qs) {
    if (st.pairs.size() >= tf::kMaxPairs) break;
    tf::Pair p;
    p.label = q.label;
    p.decimals = (uint8_t)(q.decimals < 0 ? 0 : (q.decimals > 8 ? 8 : q.decimals));
    p.mid = (float)q.mid;
    p.hasChange = q.hours > 0;
    p.changePct = (float)q.changePct;
    p.hours = (uint8_t)q.hours;
    p.hasRange = q.hi > 0 && q.lo > 0;
    p.hi = (float)q.hi;
    p.lo = (float)q.lo;
    p.symbol = q.symbol;
    st.pairs.push_back(p);
  }
  return tf::encode(st);
}

void task(void *) {
  std::string curUrl;
  mesh::Link link;
  bool up = false;
  uint32_t upAtS = 0, nextPriceS = 0, nextInfoS = 0, nextDataS = 0;
  uint32_t hourStartS = 0, hourAirMs = 0;
  Msg m;

  for (;;) {
    std::string url, name;
    int everyMin, dataMin;
    {
      StateGuard g;
      url = g_cfg.meshUrl;
      everyMin = g_cfg.meshEveryMin;
      dataMin = g_cfg.meshDataMin;
      name = g_cfg.name;
    }
    if (url != curUrl) {
      curUrl = url;
      up = false;
      if (url.empty()) {
        if (g_radioInit) g_radio.sleep();
        setStatus(false, false, "", 0);
        xlog("mesh off");
      } else {
        std::string perr;
        String rerr;
        if (!mesh::parseShareUrl(url, link, perr, kMaxPowerDbm)) {
          setStatus(true, false, perr.c_str(), 0);
        } else if (!radioUp(link.radio, rerr)) {
          setStatus(true, false, rerr, link.radio.freqMHz);
        } else {
          up = true;
          upAtS = nowS();
          nextPriceS = upAtS + kFirstPriceS;
          nextInfoS = upAtS + kNodeInfoFirstS;
          nextDataS = upAtS + kFirstPriceS;
          setStatus(true, true, "", link.radio.freqMHz);
          xlog("mesh on %s %.3f MHz %s ch=%s", link.radio.regionName.c_str(), link.radio.freqMHz,
               link.radio.presetName.c_str(), link.ch.name.c_str());
        }
      }
    }

    bool got = g_q && xQueueReceive(g_q, &m, pdMS_TO_TICKS(1000)) == pdTRUE;
    if (!up) continue;

    uint32_t now = nowS();
    if (now - hourStartS >= 3600) {
      hourStartS = now;
      hourAirMs = 0;
    }
    // Regional duty-cycle cap (EU 868 is 10%); keep half of it as margin.
    uint32_t budgetMs = (uint32_t)link.radio.dutyPct * 3600UL * 10UL / 2UL;

    std::vector<uint8_t> frame;
    String what;
    if (got && m.kind == Msg::Alert) {
      tf::Alert a;
      a.time = unixNow();
      a.seq = ++g_seq;
      a.kind = tf::kPayment;
      a.title = m.text;
      a.big = m.big;
      a.sub = m.sub;
      frame = mesh::dataPacket(g_nodeNum, packetId(), link, tf::kPort, tf::encode(a));
      what = String("Display alert: ") + m.big;
    } else if (got) {
      frame = mesh::textPacket(g_nodeNum, packetId(), link, m.text);
      what = m.text;
    } else if (dataMin > 0 && (int32_t)(now - nextDataS) >= 0) {
      std::vector<mesh::Quote> qs = buildQuotes();
      if (qs.empty()) {
        nextDataS = now + 30;  // no price yet
        continue;
      }
      nextDataS = now + (uint32_t)dataMin * 60;
      frame = mesh::dataPacket(g_nodeNum, packetId(), link, tf::kPort, stateFrame(qs, dataMin));
      what = "";  // keep the last text line on the status card
    } else if ((int32_t)(now - nextInfoS) >= 0) {
      nextInfoS = now + kNodeInfoEveryS;
      std::string longName = name.empty() ? "XRP Ticker" : "XRP Ticker " + name;
      if (longName.size() > 39) longName.resize(39);
      frame = mesh::buildPacket(g_nodeNum, packetId(), link.ch, link.radio.hopLimit,
                                mesh::encodeData(mesh::kPortNodeInfo,
                                                 mesh::encodeUser(g_nodeNum, longName, "XRPT", mesh::kHwHeltecV3)));
    } else if ((int32_t)(now - nextPriceS) >= 0) {
      std::string line = mesh::priceLine(buildQuotes());
      if (line.empty()) {
        nextPriceS = now + 30;  // no price yet
        continue;
      }
      nextPriceS = now + (uint32_t)everyMin * 60;
      frame = mesh::textPacket(g_nodeNum, packetId(), link, line);
      what = line.c_str();
    } else {
      continue;
    }
    uint32_t air = mesh::airtimeMs(link.radio, frame.size());
    if (hourAirMs + air > budgetMs) {
      xlog("mesh skip: duty cycle");
      continue;
    }
    hourAirMs += air;
    if (sendFrame(frame, what)) xlog("mesh sent %u bytes %u ms", (unsigned)frame.size(), (unsigned)air);
  }
}

bool enqueue(const String &text) {
  if (!g_q) return false;
  Msg m;
  strlcpy(m.text, text.c_str(), sizeof(m.text));
  m.big[0] = m.sub[0] = 0;
  return xQueueSend(g_q, &m, 0) == pdTRUE;
}

bool enqueueAlert(const String &title, const String &big, const String &sub) {
  if (!g_q) return false;
  Msg m;
  m.kind = Msg::Alert;
  strlcpy(m.text, title.c_str(), tf::kMaxText + 1);
  strlcpy(m.big, big.c_str(), sizeof(m.big));
  strlcpy(m.sub, sub.c_str(), sizeof(m.sub));
  return xQueueSend(g_q, &m, 0) == pdTRUE;
}

}  // namespace

void meshBegin() {
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  g_nodeNum = ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) | ((uint32_t)mac[4] << 8) | mac[5];
  g_stMx = xSemaphoreCreateMutex();
  g_q = xQueueCreate(6, sizeof(Msg));
  xTaskCreatePinnedToCore(task, "mesh", 6144, nullptr, 1, nullptr, 1);
}

void meshPayment(const String &text, const String &big, const String &sub) {
  bool on, feed;
  {
    StateGuard g;
    on = !g_cfg.meshUrl.empty() && g_cfg.meshPayments;
    feed = g_cfg.meshDataMin > 0;
  }
  if (!on) return;
  if (feed) enqueueAlert("PAYMENT RECEIVED", big, sub);
  enqueue(text);
}

bool meshTest() {
  bool on;
  {
    StateGuard g;
    on = !g_cfg.meshUrl.empty();
  }
  if (!on) return false;
  return enqueue("XRP Ticker test message");
}

void meshStateJson(JsonObject o) {
  if (!g_stMx) return;
  xSemaphoreTake(g_stMx, portMAX_DELAY);
  o["on"] = g_st.on;
  o["ok"] = g_st.ok;
  o["msg"] = g_st.msg;
  o["freq"] = g_st.freq;
  o["sent"] = g_st.sent;
  o["ago_s"] = g_st.lastS ? (int32_t)(nowS() - g_st.lastS) : -1;
  o["last"] = g_st.last;
  char id[12];
  snprintf(id, sizeof(id), "!%08x", (unsigned)g_nodeNum);
  o["node"] = id;
  xSemaphoreGive(g_stMx);
}
