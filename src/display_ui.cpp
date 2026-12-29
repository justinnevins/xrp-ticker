// OLED views, QR setup screen, toast, burn-in shift, brightness, night mode, rotation, alerts.
#include "display_ui.h"

#include "battery.h"

#include <SSD1306Wire.h>
#include <WiFi.h>
#include <math.h>
#include <time.h>

#include <string>

#include "board.h"
#include "config_schema.h"
#include "currency.h"
#include "feed.h"
#include "mesh.h"
#include "net.h"
#include "price_engine.h"
#include "state.h"
#include "xrp_logo.h"

extern "C" {
}

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif

static SSD1306Wire display(OLED_I2C_ADDR, PIN_OLED_SDA, PIN_OLED_SCL, GEOMETRY_128_64, I2C_ONE);

static const uint32_t kRenderMs = 200;
static const uint32_t kShiftMs = 5UL * 60UL * 1000UL;
static const int kChartPoints = 128;
static const int kSparkW = 64;          // sparkline width on the ticker view (px)
static const uint32_t kAlertFlashMs = 500;
static const int kAlertQueue = 4;

// Small mutex for the toast, hold overlay and frame snapshot (never held across I2C).
static SemaphoreHandle_t gMu = nullptr;
static String gToast;
static uint32_t gToastUntil = 0;
static float gHold = -1;
static uint8_t gSnap[1024];
static bool gSplashShown = false;

// Alert overlay queue (guarded by gMu).
struct AlertMsg {
  String title, big, sub;
  uint32_t timeoutS = 0;
  bool led = false;
  uint32_t shownAt = 0;  // millis() when first drawn, 0 = not yet
};
static AlertMsg gAlerts[kAlertQueue];
static int gAlertN = 0;
static bool gLedOn = false;

// Touched only from the render path (displayLoop caller).
static uint32_t gLastRender = 0;
static int gContrast = -1;
static bool gInverted = false;
static int gLastShown = -1;
static uint8_t gShiftStep = 0;
static uint32_t gShiftAt = 0;
// Guarded by the state lock.
static uint32_t gLastRotateS = 0;

static void muLock() {
  if (gMu) xSemaphoreTake(gMu, portMAX_DELAY);
}
static void muUnlock() {
  if (gMu) xSemaphoreGive(gMu);
}

static void snapshotFrame() {
  muLock();
  memcpy(gSnap, display.buffer, sizeof(gSnap));
  muUnlock();
}

static void flush() {
  display.display();
  snapshotFrame();
}

static void text(int x, int y, const uint8_t *font, OLEDDISPLAY_TEXT_ALIGNMENT al, const String &s) {
  display.setFont(font);
  display.setTextAlignment(al);
  display.drawString(x, y, s);
}

// Picks the largest of 24/16/10 px fonts that fits maxW.
static const uint8_t *fitFont(const String &s, int maxW) {
  display.setFont(ArialMT_Plain_24);
  if (display.getStringWidth(s) <= maxW) return ArialMT_Plain_24;
  display.setFont(ArialMT_Plain_16);
  if (display.getStringWidth(s) <= maxW) return ArialMT_Plain_16;
  return ArialMT_Plain_10;
}

static String fmtNum(double v, int decimals) {
  if (!price::has(v)) return String("--");
  char b[40];
  snprintf(b, sizeof(b), "%.*f", decimals, v);
  return String(b);
}

static String hostOf(const String &url) {
  NodeUrl nu;
  if (parseNodeUrl(std::string(url.c_str()), nu)) return String(nu.host.c_str());
  return url;
}

// Everything a frame needs, copied under the state lock.
struct Frame {
  Mode mode = Mode::Connecting;
  String view;
  String apSsid, apPin, ip, nodeUrl, mdnsName;
  int rssi = 0;
  NodeTls tls = NodeTls::None;
  bool nodeConnected = false;
  uint32_t ledger = 0, pingMs = 0;
  bool portfolioLoaded = false;
  double portfolioXrp = 0;
  bool haveWallets = false;
  int shown = 0;
  int pairCount = 0;
  String label, symbol, currencyName;
  String quoteSymbol;  // symbol of the token, for money values
  bool flip = false;   // token priced in XRP
  int decimals = 4;
  double bid = NAN, ask = NAN, amm = NAN, mid = NAN, pct = NAN;
  price::Source source = price::Source::None;
  bool noOffers = false;
  float chart[kChartPoints];
  int chartN = 0;
  bool spark = false;  // sparkline on the ticker view
  // Receive-only mode.
  bool rx = false;
  int rxAgeS = -1;  // since the last prices, -1 = none yet
  bool rxStale = false;
  int hours = 0;    // span of the sender's change figure
  float hi = 0, lo = 0;
};

static bool viewInList(const String &v) {
  for (const auto &n : g_cfg.views)
    if (v == n.c_str()) return true;
  return false;
}

static bool isRotating(const String &v) { return v == "ticker" || v == "chart" || v == "logo"; }

// Must hold the state lock. Returns the effective shown index.
static int clampShown() {
  int n = statePairCount();
  if (n <= 0) return 0;
  if (g_state.shownPair < 0 || g_state.shownPair >= n) g_state.shownPair = 0;
  return g_state.shownPair;
}

// A receive-only ticker has no portfolio: it asks no node for balances.
static bool viewUsable(const String &v) { return !(stateReceiveOnly() && v == "portfolio"); }

static void collect(Frame &f) {
  StateGuard g;
  f.mode = g_state.mode;
  f.view = g_state.view;
  f.apSsid = g_state.apSsid;
  f.apPin = g_state.apPin;
  f.ip = g_state.ip;
  f.nodeUrl = g_state.nodeUrl;
  f.rssi = g_state.rssi;
  f.tls = g_state.tls;
  f.nodeConnected = g_state.nodeConnected;
  f.ledger = g_state.ledger;
  f.pingMs = g_state.pingMs;
  f.portfolioLoaded = g_state.portfolioLoaded;
  f.portfolioXrp = g_state.portfolioXrp;
  f.haveWallets = !g_cfg.wallets.empty();
  f.mdnsName = g_cfg.name.c_str();
  f.pairCount = g_state.pairCount;
  int idx = clampShown();
  f.shown = idx;
  f.rx = stateReceiveOnly();
  if (f.rx) {
    if (g_state.rxAtS) {
      f.rxAgeS = (int)(nowS() - g_state.rxAtS);
      f.rxStale = (uint32_t)f.rxAgeS > feed::staleAfterS(g_state.rxEveryMin);
    }
    if (idx < g_state.pairCount) {
      const RxPair &r = g_state.rx[idx];
      f.label = r.label.c_str();
      f.symbol = r.symbol.c_str();
      f.quoteSymbol = f.symbol;
      f.decimals = r.decimals;
      f.hours = r.hours;
      f.hi = r.hi;
      f.lo = r.lo;
    } else {
      f.label = "XRP Ticker";
    }
  } else if (idx < (int)g_cfg.pairs.size()) {
    const PairCfg &pc = g_cfg.pairs[idx];
    f.label = pc.label.c_str();
    f.symbol = pc.symbol.c_str();
    f.quoteSymbol = pc.quoteSymbol.c_str();
    f.flip = pc.flip;
    f.currencyName = currency::displayName(pc.currency).c_str();
    f.decimals = pc.decimals;
  }
  if (idx < g_state.pairCount) {
    const PairState &p = g_state.pairs[idx];
    f.bid = p.bid;
    f.ask = p.ask;
    f.amm = p.amm;
    f.mid = p.mid;
    f.pct = p.pct;
    f.source = p.source;
    f.noOffers = p.noOffers;
    if (f.view == "chart") {
      int cnt = p.hist.chartCount();
      int n = cnt < kChartPoints ? cnt : kChartPoints;
      int first = cnt - n;
      for (int i = 0; i < n; i++) f.chart[i] = p.hist.chartAt(first + i);
      f.chartN = n;
    } else if (f.view == "ticker" && g_cfg.sparkline) {
      f.spark = true;
      f.chartN = price::sparkline(p.hist, f.chart, kSparkW);
    }
  }
}

static String priceStr(const Frame &f, double v) { return f.symbol + fmtNum(v, f.decimals); }

static void drawHeader(const Frame &f, const String &left, bool wifiUp) {
  text(0, 0, ArialMT_Plain_10, TEXT_ALIGN_LEFT, left);
  const char *st;
  if (f.rx)
    st = f.rxAgeS < 0 ? "WAIT" : f.rxStale ? "STALE" : "MESH";
  else if (f.mode == Mode::Connecting || !wifiUp)
    st = "NO WIFI";
  else if (f.nodeConnected && price::has(f.mid))
    st = "LIVE";
  else
    st = "...";
  text(127, 0, ArialMT_Plain_10, TEXT_ALIGN_RIGHT, st);
  // Battery icon left of the status word: 10x6 body, 1 px nub, fill by charge.
  int pct = batteryPercent();
  if (pct >= 0) {
    display.setFont(ArialMT_Plain_10);
    int x = 127 - display.getStringWidth(st) - 15;
    const int y = 3;
    display.drawRect(x, y, 11, 7);
    display.fillRect(x + 11, y + 2, 1, 3);
    int w = (pct * 9 + 50) / 100;
    if (w > 0) display.fillRect(x + 1, y + 1, w, 5);
  }
}

static void drawCentered(int y, const String &s) { text(64, y, ArialMT_Plain_10, TEXT_ALIGN_CENTER, s); }

// Line through f.chart[0..chartN) scaled to the box (x, y, w, h).
static void drawSpark(const Frame &f, int x, int y, int w, int h) {
  float lo = f.chart[0], hi = f.chart[0];
  for (int i = 1; i < f.chartN; i++) {
    if (f.chart[i] < lo) lo = f.chart[i];
    if (f.chart[i] > hi) hi = f.chart[i];
  }
  auto yOf = [&](float v) -> int {
    if (hi <= lo) return y + h / 2;
    return y + h - 1 - (int)lroundf((v - lo) / (hi - lo) * (float)(h - 1));
  };
  auto xOf = [&](int i) -> int { return x + (int)lroundf((float)i * (float)(w - 1) / (float)(f.chartN - 1)); };
  int px = xOf(0), py = yOf(f.chart[0]);
  for (int i = 1; i < f.chartN; i++) {
    int nx = xOf(i), ny = yOf(f.chart[i]);
    display.drawLine(px, py, nx, ny);
    px = nx;
    py = ny;
  }
}

static String fmtAge(int s) {
  if (s < 120) return String(s) + "s";
  if (s < 7200) return String(s / 60) + "m";
  return String(s / 3600) + "h";
}

static void drawWaiting() {
  MeshRxInfo r = meshRxInfo();
  if (!r.ok) {
    drawCentered(20, r.msg.length() ? r.msg : String("Starting radio..."));
  } else {
    drawCentered(16, "Waiting for mesh");
    drawCentered(30, String(r.freq, 3) + " MHz");
  }
  drawCentered(50, "Hold PRG: settings");
}

static void drawTicker(const Frame &f, bool wifiUp) {
  drawHeader(f, f.label, wifiUp);
  if (f.rx && !price::has(f.mid)) {
    drawWaiting();
    return;
  }
  if (!price::has(f.mid)) {
    String msg;
    if (f.mode == Mode::Connecting || !wifiUp || !f.nodeConnected)
      msg = "Connecting...";
    else if (f.noOffers)
      msg = "No offers for pair";
    else
      msg = "Waiting for price";
    text(64, 24, ArialMT_Plain_16, TEXT_ALIGN_CENTER, msg);
    return;
  }
  String p = priceStr(f, f.mid);
  text(64, 16, fitFont(p, 128), TEXT_ALIGN_CENTER, p);

  String ch;
  if (!price::has(f.pct) || fabs(f.pct) < 0.005) {
    ch = "-- 0.00%";
  } else {
    char b[24];
    snprintf(b, sizeof(b), "%c %.2f%%", f.pct > 0 ? '^' : 'v', fabs(f.pct));
    ch = b;
  }
  // The sender's change covers hours, not this ticker's alert window.
  if (f.rx) ch = f.hours > 0 ? ch + " " + String(f.hours) + "h" : String("");
  if (f.spark && f.chartN >= 2) {
    // 24h sparkline on the left of the change row, change on the right.
    drawSpark(f, 0, 43, kSparkW, 9);
    text(127, 41, ArialMT_Plain_10, TEXT_ALIGN_RIGHT, ch);
  } else {
    drawCentered(41, ch);
  }

  if (f.rx) {
    // No bid or ask in the frames: show the sender's range, or how old the price is.
    if (f.rxStale)
      drawCentered(53, "No update for " + fmtAge(f.rxAgeS));
    else if (f.lo > 0 && f.hi > 0) {
      text(0, 53, ArialMT_Plain_10, TEXT_ALIGN_LEFT, "L " + fmtNum(f.lo, f.decimals));
      text(127, 53, ArialMT_Plain_10, TEXT_ALIGN_RIGHT, "H " + fmtNum(f.hi, f.decimals));
    } else
      drawCentered(53, "Updated " + fmtAge(f.rxAgeS) + " ago");
    return;
  }

  // Same bottom row for every pair: bid and ask from the order book. The AMM
  // price is shown only when the book has neither side.
  if (price::has(f.bid) || price::has(f.ask)) {
    if (price::has(f.bid)) text(0, 53, ArialMT_Plain_10, TEXT_ALIGN_LEFT, "B " + fmtNum(f.bid, f.decimals));
    if (price::has(f.ask)) text(127, 53, ArialMT_Plain_10, TEXT_ALIGN_RIGHT, "A " + fmtNum(f.ask, f.decimals));
  } else if (price::has(f.amm)) {
    drawCentered(53, "AMM " + fmtNum(f.amm, f.decimals));
  }
}

static void drawChart(const Frame &f, bool wifiUp) {
  drawHeader(f, f.label + " 24h", wifiUp);
  if (f.rx && !price::has(f.mid)) {
    drawWaiting();
    return;
  }
  if (f.chartN < 2) {
    drawCentered(26, f.rx ? "Collecting data" : "Collecting data (1/min)");
    return;
  }
  float lo = f.chart[0], hi = f.chart[0];
  for (int i = 1; i < f.chartN; i++) {
    if (f.chart[i] < lo) lo = f.chart[i];
    if (f.chart[i] > hi) hi = f.chart[i];
  }
  const int top = 13, bottom = 52;
  auto yOf = [&](float v) -> int {
    if (hi <= lo) return (top + bottom) / 2;
    float t = (v - lo) / (hi - lo);
    return bottom - (int)lroundf(t * (bottom - top));
  };
  auto xOf = [&](int i) -> int { return (int)lroundf((float)i * 127.0f / (float)(f.chartN - 1)); };
  int px = xOf(0), py = yOf(f.chart[0]);
  for (int i = 1; i < f.chartN; i++) {
    int x = xOf(i), y = yOf(f.chart[i]);
    display.drawLine(px, py, x, y);
    px = x;
    py = y;
  }
  text(0, 53, ArialMT_Plain_10, TEXT_ALIGN_LEFT, "L " + fmtNum(lo, f.decimals));
  text(127, 53, ArialMT_Plain_10, TEXT_ALIGN_RIGHT, "H " + fmtNum(hi, f.decimals));
}

static void drawPortfolio(const Frame &f, bool wifiUp) {
  drawHeader(f, "Portfolio", wifiUp);
  if (!f.haveWallets) {
    drawCentered(20, "Add wallets at");
    drawCentered(34, f.mdnsName + ".local");
    return;
  }
  if (!f.portfolioLoaded) {
    text(64, 24, ArialMT_Plain_16, TEXT_ALIGN_CENTER, "Loading...");
    return;
  }
  drawCentered(14, fmtNum(f.portfolioXrp, 2) + " XRP");
  double rate = price::quotePerXrp(f.mid, f.flip);
  String v = price::has(rate) ? f.quoteSymbol + fmtNum(f.portfolioXrp * rate, f.decimals > 2 ? 2 : f.decimals) : String("--");
  text(64, 26, fitFont(v, 128), TEXT_ALIGN_CENTER, v);
  if (price::has(rate)) drawCentered(53, "@ " + f.quoteSymbol + fmtNum(rate, f.decimals));
}

// Calm view: the X on the left, short price, pair and change on the right.
static void drawLogoView(const Frame &f, bool wifiUp) {
  display.drawXbm(2, 12, kXrpLogo40W, kXrpLogo40H, kXrpLogo40);
  const int right = 127, maxW = 127 - (2 + kXrpLogo40W + 10);  // 0.25x clear space
  if (!price::has(f.mid)) {
    const char *st = f.rx ? "WAIT" : (f.mode == Mode::Connecting || !wifiUp) ? "NO WIFI" : "...";
    text(right, 20, ArialMT_Plain_10, TEXT_ALIGN_RIGHT, st);
    text(right, 36, ArialMT_Plain_10, TEXT_ALIGN_RIGHT, f.label);
    return;
  }
  // Drop decimals (down to 2) before dropping to a smaller font, so the price stays big.
  String p;
  const uint8_t *font = ArialMT_Plain_10;
  int minD = f.decimals < 2 ? f.decimals : 2;
  for (int d = f.decimals;; d--) {
    p = f.symbol + fmtNum(f.mid, d);
    font = fitFont(p, maxW);
    if (font == ArialMT_Plain_24 || d <= minD) break;
  }
  text(right, font == ArialMT_Plain_24 ? 6 : 10, font, TEXT_ALIGN_RIGHT, p);
  text(right, 36, ArialMT_Plain_10, TEXT_ALIGN_RIGHT, f.label);
  String ch = "-- 0.00%";
  if (price::has(f.pct) && fabs(f.pct) >= 0.005) {
    char b[24];
    snprintf(b, sizeof(b), "%c %.2f%%", f.pct > 0 ? '^' : 'v', fabs(f.pct));
    ch = b;
  }
  if (f.rx && f.rxStale) ch = "STALE " + fmtAge(f.rxAgeS);
  text(right, 48, ArialMT_Plain_10, TEXT_ALIGN_RIGHT, ch);
}

static String fitRow(String host, const String &suffix, bool trimHost) {
  if (host.length() > 21) host = host.substring(0, 21);
  display.setFont(ArialMT_Plain_10);
  if (trimHost) {
    while (host.length() > 1 && display.getStringWidth(host + suffix) > 128) host.remove(host.length() - 1);
    return host + suffix;
  }
  if (display.getStringWidth(host + suffix) <= 128) return host + suffix;
  return host;
}

static void drawReceiveStatus(const Frame &f, bool wifiUp) {
  MeshRxInfo r = meshRxInfo();
  text(0, 0, ArialMT_Plain_10, TEXT_ALIGN_LEFT, "Receive only");
  if (batteryPercent() >= 0)
    text(127, 0, ArialMT_Plain_10, TEXT_ALIGN_RIGHT, "Bat " + String(batteryPercent()) + "%");
  text(0, 13, ArialMT_Plain_10, TEXT_ALIGN_LEFT, r.ok ? String(r.freq, 3) + " MHz" : r.msg);
  text(0, 26, ArialMT_Plain_10, TEXT_ALIGN_LEFT,
       f.rxAgeS < 0 ? String("Nothing heard yet") : "Last prices " + fmtAge(f.rxAgeS) + " ago");
  text(0, 39, ArialMT_Plain_10, TEXT_ALIGN_LEFT, r.heard ? "Signal " + String(r.rssi) + " dBm" : String("Signal -"));
  text(0, 52, ArialMT_Plain_10, TEXT_ALIGN_LEFT, wifiUp ? "IP " + f.ip : String("No Wi-Fi (not needed)"));
}

static void drawNetwork(const Frame &f, bool wifiUp) {
  if (f.rx) {
    drawReceiveStatus(f, wifiUp);
    return;
  }
  String host = hostOf(f.nodeUrl);
  if (host.length() == 0) host = "-";
  String row1;
  if (!f.nodeConnected) {
    row1 = fitRow(host, " offline", true);
  } else if (f.tls == NodeTls::None) {
    row1 = fitRow(host, " LAN", false);
  } else if (f.tls == NodeTls::Unverified) {
    row1 = fitRow(host, " UNVERIFIED", false);
  } else {
    row1 = fitRow(host, "", false);
  }
  text(0, 0, ArialMT_Plain_10, TEXT_ALIGN_LEFT, row1);
  text(0, 13, ArialMT_Plain_10, TEXT_ALIGN_LEFT, f.ledger ? "Ledger " + String(f.ledger) : String("Ledger -"));
  text(0, 26, ArialMT_Plain_10, TEXT_ALIGN_LEFT,
       (f.nodeConnected && f.pingMs) ? "Ping " + String(f.pingMs) + " ms" : String("Ping -"));
  if (batteryPercent() >= 0)
    text(127, 26, ArialMT_Plain_10, TEXT_ALIGN_RIGHT,
         "Bat " + String(batteryPercent()) + "%");
  text(0, 39, ArialMT_Plain_10, TEXT_ALIGN_LEFT, wifiUp ? "Wi-Fi " + String(f.rssi) + " dBm" : String("Wi-Fi -"));
  text(0, 52, ArialMT_Plain_10, TEXT_ALIGN_LEFT, "IP " + (f.ip.length() ? f.ip : String("-")));
}

// Setup screen: the hotspot name and PIN, big enough to read across a desk.
// A QR code was dropped: at 2 px per module the code is ~10 mm wide on this
// panel, too small for phone cameras to focus on.
static void drawSetup(const Frame &f) {
  text(64, 0, ArialMT_Plain_10, TEXT_ALIGN_CENTER, "SETUP: join Wi-Fi");
  text(64, 12, ArialMT_Plain_16, TEXT_ALIGN_CENTER, f.apSsid);
  text(64, 31, ArialMT_Plain_10, TEXT_ALIGN_CENTER, "PIN (password)");
  text(64, 43, ArialMT_Plain_16, TEXT_ALIGN_CENTER, f.apPin);
}

static void drawBox(int x, int y, int w, int h) {
  display.setColor(BLACK);
  display.fillRect(x, y, w, h);
  display.setColor(WHITE);
  display.drawRect(x, y, w, h);
}

// Takes the alert to show now (dropping any that timed out). Returns false when none.
static bool currentAlert(AlertMsg &out, int &queued) {
  uint32_t now = millis();
  muLock();
  while (gAlertN > 0) {
    AlertMsg &a = gAlerts[0];
    if (a.shownAt == 0) a.shownAt = now ? now : 1;
    if (a.timeoutS > 0 && now - a.shownAt >= a.timeoutS * 1000UL) {
      for (int i = 1; i < gAlertN; i++) gAlerts[i - 1] = gAlerts[i];
      gAlertN--;
      gAlerts[gAlertN] = AlertMsg();
      continue;
    }
    break;
  }
  bool have = gAlertN > 0;
  if (have) {
    out = gAlerts[0];
    queued = gAlertN - 1;
  }
  muUnlock();
  return have;
}

// Full-screen bold alert. Flashes by swapping white-on-black and black-on-white.
static void drawAlert(const AlertMsg &a, bool inv, int queued) {
  if (inv) {
    display.setColor(WHITE);
    display.fillRect(0, 0, 128, 64);
    display.setColor(BLACK);
  } else {
    display.setColor(WHITE);
    display.drawRect(0, 0, 128, 64);
  }
  text(64, 1, ArialMT_Plain_10, TEXT_ALIGN_CENTER, a.title);
  const uint8_t *font = fitFont(a.big, 122);
  int y = font == ArialMT_Plain_24 ? 13 : font == ArialMT_Plain_16 ? 17 : 20;
  text(64, y, font, TEXT_ALIGN_CENTER, a.big);
  text(65, y, font, TEXT_ALIGN_CENTER, a.big);  // second pass 1 px right = bold
  if (a.sub.length()) text(64, 39, ArialMT_Plain_10, TEXT_ALIGN_CENTER, a.sub);
  String foot = queued > 0 ? "PRG: next (" + String(queued) + " more)" : String("Press PRG to close");
  text(64, 51, ArialMT_Plain_10, TEXT_ALIGN_CENTER, foot);
  display.setColor(WHITE);
}

static void setLed(bool on) {
  if (on == gLedOn) return;
  gLedOn = on;
  digitalWrite(PIN_LED, on ? HIGH : LOW);
}

static void drawOverlays() {
  String toast;
  uint32_t until;
  float hold;
  muLock();
  toast = gToast;
  until = gToastUntil;
  hold = gHold;
  muUnlock();
  if (hold >= 0) {
    if (hold > 1) hold = 1;
    drawBox(2, 16, 124, 32);
    text(64, 19, ArialMT_Plain_10, TEXT_ALIGN_CENTER, "Keep holding for setup");
    display.drawRect(10, 36, 108, 8);
    int w = (int)lroundf(hold * 104.0f);
    if (w > 0) display.fillRect(12, 38, w, 4);
  } else if (toast.length() && (int32_t)(millis() - until) < 0) {
    drawBox(9, 21, 110, 22);
    display.setFont(ArialMT_Plain_10);
    String t = toast;
    while (t.length() > 1 && display.getStringWidth(t) > 104) t.remove(t.length() - 1);
    text(64, 26, ArialMT_Plain_10, TEXT_ALIGN_CENTER, t);
  }
}

// Offsets the whole buffer by (dx, dy), each 0 or 1, filling with black.
static void shiftBuffer(int dx, int dy) {
  uint8_t *b = display.buffer;
  if (!b) return;
  if (dx) {
    for (int page = 0; page < 8; page++) {
      uint8_t *row = b + page * 128;
      memmove(row + 1, row, 127);
      row[0] = 0;
    }
  }
  if (dy) {
    for (int x = 0; x < 128; x++) {
      for (int page = 7; page > 0; page--) {
        b[page * 128 + x] = (uint8_t)((b[page * 128 + x] << 1) | (b[(page - 1) * 128 + x] >> 7));
      }
      b[x] = (uint8_t)(b[x] << 1);
    }
  }
}

static int parseHm(const std::string &s) {
  if (s.size() < 5) return -1;
  int h = atoi(s.substr(0, 2).c_str());
  int m = atoi(s.substr(3, 2).c_str());
  return h * 60 + m;
}

static int effectiveBrightness() {
  int base, nightB, s, e;
  bool nightOn;
  {
    StateGuard g;
    base = g_cfg.brightness;
    nightB = g_cfg.nightBrightness;
    nightOn = g_cfg.nightOn;
    s = parseHm(g_cfg.nightStart);
    e = parseHm(g_cfg.nightEnd);
  }
  int out = base;
  if (nightOn && s >= 0 && e >= 0 && s != e && netTimeValid()) {
    time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    int cur = tmv.tm_hour * 60 + tmv.tm_min;
    bool inNight = (s < e) ? (cur >= s && cur < e) : (cur >= s || cur < e);
    if (inNight) out = nightB;
  }
  if (out < 1) out = 1;
  if (out > 255) out = 255;
  return out;
}

void displayBegin() {
  if (!gMu) gMu = xSemaphoreCreateMutex();
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);
  pinMode(PIN_VEXT, OUTPUT);
  digitalWrite(PIN_VEXT, LOW);
  delay(100);
  pinMode(PIN_OLED_RST, OUTPUT);
  digitalWrite(PIN_OLED_RST, LOW);
  delay(20);
  digitalWrite(PIN_OLED_RST, HIGH);
  delay(20);
  display.init();
  bool flip;
  int br;
  {
    StateGuard g;
    flip = g_cfg.flip;
    br = g_cfg.brightness;
  }
  if (flip) display.flipScreenVertically();
  if (br < 1) br = 1;
  if (br > 255) br = 255;
  display.setContrast((uint8_t)br);
  gContrast = br;
  display.clear();
  flush();
  gShiftAt = millis();
}

void displaySplash() {
  display.clear();
  display.setColor(WHITE);
  // X at 48 px (brand kit minimum is about 31 px on this panel), 0.25x clear space, text right.
  display.drawXbm(2, 8, kXrpLogo48W, kXrpLogo48H, kXrpLogo48);
  const int x = 2 + kXrpLogo48W + 12;
  text(x, 8, ArialMT_Plain_16, TEXT_ALIGN_LEFT, "XRP");
  text(x, 25, ArialMT_Plain_16, TEXT_ALIGN_LEFT, "Ticker");
  String v = String("v") + FW_VERSION;
  display.setFont(ArialMT_Plain_10);
  if (display.getStringWidth(v) > 128 - x && v.indexOf('-') > 0) v = v.substring(0, v.indexOf('-')) + "+";
  text(x, 46, ArialMT_Plain_10, TEXT_ALIGN_LEFT, v);
  flush();
  gSplashShown = true;
}

void displayResetCountdown(int secondsLeft) {
  display.clear();
  display.setColor(WHITE);
  if (secondsLeft > 0) text(64, 22, ArialMT_Plain_16, TEXT_ALIGN_CENTER, "Reset in " + String(secondsLeft) + "...");
  flush();
}

void displayLowBattery(float volts) {
  display.clear();
  display.setColor(WHITE);
  text(64, 4, ArialMT_Plain_16, TEXT_ALIGN_CENTER, "Battery low");
  text(64, 26, ArialMT_Plain_10, TEXT_ALIGN_CENTER, String(volts, 2) + " V. Plug in USB-C");
  text(64, 42, ArialMT_Plain_10, TEXT_ALIGN_CENTER, "Or press PRG to start now");
  flush();
}

void displayOff() {
  display.clear();
  flush();
  display.displayOff();
  digitalWrite(PIN_VEXT, HIGH);
}

void displayLoop() {
  uint32_t now = millis();
  if (gLastRender != 0 && now - gLastRender < kRenderMs) return;
  gLastRender = now ? now : 1;
  if (gSplashShown) gSplashShown = false;

  // Brightness.
  int br = effectiveBrightness();
  {
    StateGuard g;
    g_state.brightness = (uint8_t)br;
  }
  if (br != gContrast) {
    display.setContrast((uint8_t)br);
    gContrast = br;
  }

  // View validity, rotation, alerts (state lock only, no I2C).
  AlertMsg alert;
  int alertQueued = 0;
  bool alertOn = currentAlert(alert, alertQueued);
  bool alertInv = alertOn && (((millis() - alert.shownAt) / kAlertFlashMs) % 2 == 0);

  String pendingToast;
  bool wantInvert = false;
  {
    StateGuard g;
    if (!viewInList(g_state.view) || !viewUsable(g_state.view)) {
      g_state.view = "ticker";
      for (const auto &v : g_cfg.views)
        if (viewUsable(v.c_str())) {
          g_state.view = v.c_str();
          break;
        }
    }
    int n = statePairCount();
    uint32_t t = nowS();
    if (g_cfg.rotateS > 0 && isRotating(g_state.view) && n > 1 && t - gLastRotateS >= (uint32_t)g_cfg.rotateS) {
      g_state.shownPair = (g_state.shownPair + 1) % n;
      gLastRotateS = t;
    }
    int idx = clampShown();
    if (idx < g_state.pairCount) {
      PairState &p = g_state.pairs[idx];
      if (p.alertAtS != 0 && t - p.alertAtS < (uint32_t)g_cfg.alertFlashS) wantInvert = true;
      if (idx != gLastShown) {
        if (p.alertPending) {
          if (p.alertAtS != 0 && t - p.alertAtS < (uint32_t)g_cfg.alertWindowMin * 60U) {
            char b[24];
            snprintf(b, sizeof(b), "%+.2f%%", price::has(p.pct) ? p.pct : 0.0);
            pendingToast = statePairLabel(idx) + " " + b;
          }
          p.alertPending = false;
        }
      }
    }
    gLastShown = idx;
    if (alertOn) wantInvert = false;  // the overlay does its own flashing
    g_state.inverted = wantInvert;
    g_state.overlayOn = alertOn;
    g_state.overlayQueued = alertOn ? alertQueued : 0;
    if (alertOn) {
      g_state.overlayTitle = alert.title;
      g_state.overlayBig = alert.big;
      g_state.overlaySub = alert.sub;
    }
  }
  setLed(alertOn && alert.led && alertInv);
  if (pendingToast.length()) displayToast(pendingToast);
  if (wantInvert != gInverted) {
    if (wantInvert)
      display.invertDisplay();
    else
      display.normalDisplay();
    gInverted = wantInvert;
  }

  Frame f;
  collect(f);
  bool wifiUp = WiFi.isConnected();

  display.clear();
  display.setColor(WHITE);
  if (f.mode == Mode::Setup) {
    drawSetup(f);
  } else if (alertOn) {
    drawAlert(alert, alertInv, alertQueued);
  } else if (f.view == "chart") {
    drawChart(f, wifiUp);
  } else if (f.view == "portfolio") {
    drawPortfolio(f, wifiUp);
  } else if (f.view == "network") {
    drawNetwork(f, wifiUp);
  } else if (f.view == "logo") {
    drawLogoView(f, wifiUp);
  } else {
    drawTicker(f, wifiUp);
  }
  drawOverlays();

  bool shiftOn;
  {
    StateGuard g;
    shiftOn = g_cfg.shift;
  }
  if (shiftOn) {
    if (millis() - gShiftAt >= kShiftMs) {
      gShiftAt = millis();
      gShiftStep = (gShiftStep + 1) & 3;
    }
    static const int8_t dxs[4] = {0, 1, 1, 0};
    static const int8_t dys[4] = {0, 0, 1, 1};
    shiftBuffer(dxs[gShiftStep], dys[gShiftStep]);
  }
  flush();
}

void displayNextView() {
  StateGuard g;
  const auto &v = g_cfg.views;
  if (v.empty()) {
    g_state.view = "ticker";
    return;
  }
  size_t cur = v.size();
  for (size_t i = 0; i < v.size(); i++)
    if (g_state.view == v[i].c_str()) cur = i;
  size_t next = (cur >= v.size()) ? 0 : (cur + 1) % v.size();
  for (size_t i = 0; i < v.size() && !viewUsable(v[next].c_str()); i++) next = (next + 1) % v.size();
  g_state.view = v[next].c_str();
}

void displayNextPair() {
  String label;
  {
    StateGuard g;
    int n = statePairCount();
    if (n > 0) {
      g_state.shownPair = (clampShown() + 1) % n;
      gLastRotateS = nowS();
      label = statePairLabel(g_state.shownPair);
    }
  }
  if (label.length()) displayToast("Pair: " + label, 1500);
}

void displayToast(const String &text, uint32_t ms) {
  muLock();
  gToast = text;
  gToastUntil = millis() + ms;
  muUnlock();
}

void displaySetupHold(float progress) {
  muLock();
  gHold = progress;
  muUnlock();
}

void displayFrame(uint8_t out[1024]) {
  muLock();
  memcpy(out, gSnap, sizeof(gSnap));
  muUnlock();
}

void displayAlert(const String &title, const String &big, const String &sub, uint32_t timeoutS, bool led) {
  muLock();
  if (gAlertN >= kAlertQueue) {
    // Full: drop the oldest waiting one (keep the one on screen).
    for (int i = 2; i < gAlertN; i++) gAlerts[i - 1] = gAlerts[i];
    gAlertN--;
  }
  AlertMsg &a = gAlerts[gAlertN++];
  a = AlertMsg();
  a.title = title;
  a.big = big;
  a.sub = sub;
  a.timeoutS = timeoutS;
  a.led = led;
  muUnlock();
}

bool displayAlertActive() {
  muLock();
  bool on = gAlertN > 0;
  muUnlock();
  return on;
}

void displayAlertDismiss() {
  muLock();
  if (gAlertN > 0) {
    for (int i = 1; i < gAlertN; i++) gAlerts[i - 1] = gAlerts[i];
    gAlertN--;
    gAlerts[gAlertN] = AlertMsg();
  }
  muUnlock();
}
