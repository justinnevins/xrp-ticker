// T114 color screen. See screen.h.
#include "screen.h"

#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <Arduino.h>
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <Fonts/FreeSansBold9pt7b.h>
#include <SPI.h>
#include <math.h>

#include "xrp_logo_alpha.h"

namespace {

const int W = 240, H = 135;

Adafruit_ST7789 g_tft(&SPI1, TFT_CS, TFT_DC, TFT_RST);
GFXcanvas16 *g_c = nullptr;

uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }

const uint16_t kBg = rgb(8, 10, 14), kInk = rgb(240, 244, 250), kMut = rgb(150, 160, 175),
               kUp = rgb(60, 210, 110), kDown = rgb(240, 80, 80), kWarn = rgb(240, 170, 40),
               kDim = rgb(110, 115, 125), kPayBg = rgb(10, 40, 24), kPayInk = rgb(120, 240, 160),
               kPaySub = rgb(190, 220, 200);

int textW(const GFXfont *f, const std::string &s) {
  int16_t x, y;
  uint16_t w, h;
  g_c->setFont(f);
  g_c->getTextBounds(s.c_str(), 0, 0, &x, &y, &w, &h);
  return (int)w + x;
}

void text(int x, int y, const GFXfont *f, uint16_t col, const std::string &s) {
  g_c->setFont(f);
  g_c->setTextColor(col);
  g_c->setCursor(x, y);
  g_c->print(s.c_str());
}

void textR(int xr, int y, const GFXfont *f, uint16_t col, const std::string &s) { text(xr - textW(f, s), y, f, col, s); }

// Battery icon whose right edge is at xr, text baseline y. Returns the width used (0 if none).
int battIcon(const Model &m, int xr, int y) {
  if (m.battPct < 0) return 0;
  const int w = 18, h = 9, x = xr - w - 2, top = y - h - 1;
  uint16_t col = m.battPct <= 15 ? kDown : (m.battPct <= 30 ? kWarn : kMut);
  g_c->drawRect(x, top, w, h, col);
  g_c->fillRect(x + w, top + 3, 2, 3, col);
  int fw = (m.battPct * (w - 4) + 50) / 100;
  if (fw > 0) g_c->fillRect(x + 2, top + 2, fw, h - 4, col);
  return w + 2;
}

std::string fmt(float v, int dec) {
  char b[24];
  snprintf(b, sizeof(b), "%.*f", dec, (double)v);
  return b;
}

// The pair's currency symbol before the price. The screen fonts are ASCII only, so a symbol
// such as the euro sign is left out rather than drawn as junk.
std::string sym(const tf::Pair &p) {
  for (unsigned char c : p.symbol)
    if (c < 0x20 || c > 0x7E) return "";
  return p.symbol;
}

std::string ago(uint32_t s) {
  char b[16];
  if (s < 90) snprintf(b, sizeof(b), "%us", (unsigned)s);
  else if (s < 5400) snprintf(b, sizeof(b), "%um", (unsigned)(s / 60));
  else snprintf(b, sizeof(b), "%uh", (unsigned)(s / 3600));
  return b;
}

// "XRP/USD" -> "USD" for the short list at the bottom.
std::string shortLabel(const std::string &l) {
  size_t p = l.find('/');
  return p == std::string::npos ? l : l.substr(p + 1);
}

void spark(const std::vector<float> &v, int x0, int y0, int w, int h, uint16_t col) {
  if (v.size() < 2) return;
  float lo = v[0], hi = v[0];
  for (float f : v) {
    lo = f < lo ? f : lo;
    hi = f > hi ? f : hi;
  }
  float span = hi - lo;
  if (span <= 0) span = 1;
  int n = (int)v.size();
  int px = 0, py = 0;
  for (int i = 0; i < n; i++) {
    int x = x0 + (int)lroundf((float)i * (w - 1) / (n - 1));
    int y = y0 + h - 1 - (int)lroundf((v[i] - lo) / span * (h - 1));
    if (i) {
      g_c->drawLine(px, py, x, y, col);
      g_c->drawLine(px, py + 1, x, y + 1, col);
    }
    px = x;
    py = y;
  }
}

// Blends the X symbol (8-bit coverage map) onto the canvas in color col.
void logo(int x0, int y0, int w, int h, const uint8_t *a, uint16_t col) {
  uint16_t *buf = g_c->getBuffer();
  int cr = (col >> 11) & 0x1F, cg = (col >> 5) & 0x3F, cb = col & 0x1F;
  for (int y = 0; y < h; y++) {
    int py = y0 + y;
    if (py < 0 || py >= H) continue;
    for (int x = 0; x < w; x++) {
      int px = x0 + x, k = a[y * w + x];
      if (px < 0 || px >= W || k == 0) continue;
      uint16_t &d = buf[py * W + px];
      int dr = (d >> 11) & 0x1F, dg = (d >> 5) & 0x3F, db = d & 0x1F;
      dr += ((cr - dr) * k) / 255;
      dg += ((cg - dg) * k) / 255;
      db += ((cb - db) * k) / 255;
      d = (uint16_t)((dr << 11) | (dg << 5) | db);
    }
  }
}

void textC(int y, const GFXfont *f, uint16_t col, const std::string &s) { text((W - textW(f, s)) / 2, y, f, col, s); }

// Startup / waiting screen: the X at 56 px (brand kit minimum is about 50 px here), name, status.
void drawListening(const Model &m) {
  logo((W - kXrpLogo56W) / 2, 10, kXrpLogo56W, kXrpLogo56H, kXrpLogo56, kInk);
  textC(96, &FreeSansBold12pt7b, kInk, "XRP Ticker");
  // A running timer, so the wait for the ticker's next send (up to its interval) never looks like a hang.
  char b[40];
  unsigned s = (unsigned)m.listenS;
  bool late = s >= 10 * 60;
  snprintf(b, sizeof(b), "%s  %u:%02u", late ? "Nothing heard yet" : "Waiting for the ticker", s / 60, s % 60);
  textC(122, &FreeSans9pt7b, late ? kWarn : kUp, b);
}

void drawMessage(const char *title, const std::string &a, const std::string &b, uint16_t col) {
  text(6, 20, &FreeSansBold12pt7b, kInk, "XRP Ticker");
  text(6, 56, &FreeSansBold12pt7b, col, title);
  text(6, 84, &FreeSans9pt7b, kMut, a);
  text(6, 106, &FreeSans9pt7b, kMut, b);
  text(6, 128, &FreeSans9pt7b, kDim, "display node " FW_VERSION);
}

void drawPrice(const Model &m) {
  const tf::State &s = m.state;
  int idx = m.shown < (int)s.pairs.size() ? m.shown : 0;
  const tf::Pair &p = s.pairs[idx];
  // header: pair label, and age + signal (amber when stale)
  text(6, 16, &FreeSansBold9pt7b, kMut, p.label);
  std::string hdr = m.stale ? "NO DATA " + ago(m.ageS) : ago(m.ageS) + "  " + std::to_string(m.rssi) + " dBm";
  textR(W - 4, 16, &FreeSans9pt7b, m.stale ? kWarn : kUp, hdr);
  battIcon(m, W - 4 - textW(&FreeSans9pt7b, hdr) - 6, 16);
  // big price, shrunk to fit
  std::string price = sym(p) + fmt(p.mid, p.decimals);
  const GFXfont *pf = &FreeSansBold24pt7b;
  if (textW(pf, price) > W - 12) pf = &FreeSansBold18pt7b;
  text(6, 60, pf, m.stale ? kDim : kInk, price);
  if (m.stale) {
    text(6, 92, &FreeSans9pt7b, kWarn, "Nothing heard from the ticker");
    text(6, 112, &FreeSans9pt7b, kWarn, "for " + ago(m.ageS) + ". Still listening.");
  } else {
    if (p.hasChange) {
      char b[24];
      snprintf(b, sizeof(b), "%+.2f%%  %uh", (double)p.changePct, (unsigned)p.hours);
      text(6, 88, &FreeSansBold12pt7b, p.changePct >= 0 ? kUp : kDown, b);
    }
    uint16_t sc = (m.spark.size() >= 2 && m.spark.back() < m.spark.front()) ? kDown : kUp;
    spark(m.spark, 132, 68, W - 136, 26, sc);
    if (p.hasRange) text(6, 110, &FreeSans9pt7b, kMut, "H " + fmt(p.hi, p.decimals) + "   L " + fmt(p.lo, p.decimals));
  }
  // other pairs along the bottom
  std::string rest;
  for (size_t i = 0; i < s.pairs.size(); i++) {
    if ((int)i == idx) continue;
    std::string part = shortLabel(s.pairs[i].label) + " " + fmt(s.pairs[i].mid, s.pairs[i].decimals);
    std::string next = rest.empty() ? part : rest + "   " + part;
    if (textW(&FreeSans9pt7b, next) > W - 10) break;
    rest = next;
  }
  if (!rest.empty()) text(6, 130, &FreeSans9pt7b, kMut, rest);
}

// Header line shared by the views: title on the left, last heard + signal on the right
// (amber "NO DATA" when stale).
void header(const Model &m, const std::string &title) {
  text(6, 16, &FreeSansBold9pt7b, kMut, title);
  std::string hdr = m.stale ? "NO DATA " + ago(m.ageS) : ago(m.ageS) + "  " + std::to_string(m.rssi) + " dBm";
  textR(W - 4, 16, &FreeSans9pt7b, m.stale ? kWarn : kUp, hdr);
  battIcon(m, W - 4 - textW(&FreeSans9pt7b, hdr) - 6, 16);
}

const tf::Pair &shownPair(const Model &m) {
  return m.state.pairs[m.shown < (int)m.state.pairs.size() ? m.shown : 0];
}

std::string changeStr(const tf::Pair &p) {
  char b[16];
  snprintf(b, sizeof(b), "%+.2f%%", (double)p.changePct);
  return b;
}

// 24 h line of the shown pair, full width.
void drawChart(const Model &m) {
  const tf::Pair &p = shownPair(m);
  text(6, 16, &FreeSansBold9pt7b, kMut, p.label + "  24h");
  textR(W - 4, 16, &FreeSansBold9pt7b, m.stale ? kWarn : kUp, m.stale ? "NO DATA " + ago(m.ageS) : sym(p) + fmt(p.mid, p.decimals));
  const uint16_t grid = rgb(30, 36, 46);
  g_c->drawFastHLine(6, 30, W - 12, grid);
  g_c->drawFastHLine(6, 108, W - 12, grid);
  if (m.spark.size() < 2) {
    unsigned every = m.state.everyMin ? m.state.everyMin : 5;
    textC(64, &FreeSans9pt7b, kMut, "Collecting the chart");
    textC(86, &FreeSans9pt7b, kMut, "one point every " + std::to_string(every) + " min");
  } else {
    uint16_t sc = m.spark.back() < m.spark.front() ? kDown : kUp;
    spark(m.spark, 6, 33, W - 12, 72, m.stale ? kDim : sc);
  }
  float lo = p.lo, hi = p.hi;
  if (!p.hasRange && m.spark.size() >= 2) {
    lo = hi = m.spark[0];
    for (float v : m.spark) {
      lo = v < lo ? v : lo;
      hi = v > hi ? v : hi;
    }
  }
  if (p.hasRange || m.spark.size() >= 2) {
    text(6, 128, &FreeSans9pt7b, kMut, "L " + fmt(lo, p.decimals));
    textR(W - 6, 128, &FreeSans9pt7b, kMut, "H " + fmt(hi, p.decimals));
  }
  if (p.hasChange) textC(128, &FreeSansBold9pt7b, p.changePct >= 0 ? kUp : kDown, changeStr(p));
}

// Every pair on one screen.
void drawPairs(const Model &m) {
  header(m, "All pairs");
  int n = (int)m.state.pairs.size();
  for (int i = 0; i < n && i < 4; i++) {
    const tf::Pair &p = m.state.pairs[i];
    int y = 46 + i * 27;
    uint16_t c = m.stale ? kDim : kInk;
    std::string name = shortLabel(p.label);
    text(6, y, &FreeSansBold12pt7b, c, name);
    std::string v = sym(p) + fmt(p.mid, p.decimals);
    int room = 164 - (6 + textW(&FreeSansBold12pt7b, name) + 8);
    const GFXfont *f = textW(&FreeSansBold12pt7b, v) > room ? &FreeSansBold9pt7b : &FreeSansBold12pt7b;
    textR(164, y, f, c, v);
    if (p.hasChange) textR(W - 6, y, &FreeSansBold9pt7b, p.changePct >= 0 ? kUp : kDown, changeStr(p));
  }
}

// The X beside a short price, pair and change.
void drawLogoView(const Model &m) {
  const tf::Pair &p = shownPair(m);
  logo(10, 28, kXrpLogo80W, kXrpLogo80H, kXrpLogo80, kInk);
  const int maxW = W - 6 - (10 + kXrpLogo80W + 20);  // 0.25x clear space
  std::string v;
  const GFXfont *f = &FreeSansBold24pt7b;
  int minD = p.decimals < 2 ? p.decimals : 2;
  for (int d = p.decimals;; d--) {  // drop decimals before dropping the font size
    v = sym(p) + fmt(p.mid, d);
    if (textW(f, v) <= maxW || d <= minD) break;
  }
  if (textW(f, v) > maxW) f = &FreeSansBold18pt7b;
  textR(W - 6, 62, f, m.stale ? kDim : kInk, v);
  textR(W - 6, 90, &FreeSansBold9pt7b, kMut, p.label);
  if (m.stale) textR(W - 6, 114, &FreeSans9pt7b, kWarn, "NO DATA " + ago(m.ageS));
  else if (p.hasChange) textR(W - 6, 114, &FreeSansBold12pt7b, p.changePct >= 0 ? kUp : kDown, changeStr(p));
}

// Link health, for when it goes quiet.
void drawStatus(const Model &m) {
  text(6, 20, &FreeSansBold12pt7b, kInk, "Status");
  char sig[32];
  snprintf(sig, sizeof(sig), "%d dBm  SNR %.1f", m.rssi, (double)m.snr);
  struct Row {
    const char *k;
    std::string v;
    uint16_t c;
  } rows[] = {
      {"Heard from ticker", ago(m.ageS) + " ago", m.stale ? kWarn : kUp},
      {"Signal", sig, kInk},
      {"Radio", m.radioText, kInk},
      {"Packets", std::to_string(m.rxCount) + " received", kInk},
      {"Firmware", FW_VERSION, kInk},
      {"Battery", m.battPct < 0 ? std::string("-") : fmt(m.battV, 2) + " V  " + std::to_string(m.battPct) + "%",
       m.battPct >= 0 && m.battPct <= 15 ? kDown : kInk},
  };
  for (int i = 0; i < 6; i++) {
    int y = 42 + i * 18;
    text(6, y, &FreeSans9pt7b, kMut, rows[i].k);
    textR(W - 6, y, &FreeSansBold9pt7b, rows[i].c, rows[i].v);
  }
}

void drawAlert(const Model &m) {
  g_c->fillScreen(kPayBg);
  text(6, 20, &FreeSansBold9pt7b, kPayInk, m.alert.title);
  const GFXfont *bf = &FreeSansBold24pt7b;
  if (textW(bf, m.alert.big) > W - 12) bf = &FreeSansBold18pt7b;
  if (textW(bf, m.alert.big) > W - 12) bf = &FreeSansBold12pt7b;
  // "25 XRP" -> "25" and the X symbol, when it fits.
  const std::string unit = " XRP";
  const std::string &big = m.alert.big;
  bool xrp = big.size() > unit.size() && big.compare(big.size() - unit.size(), unit.size(), unit) == 0;
  std::string num = xrp ? big.substr(0, big.size() - unit.size()) : big;
  const GFXfont *nf = &FreeSansBold24pt7b;
  if (xrp && 6 + textW(nf, num) + 10 + kXrpLogo36W <= W - 6) {
    text(6, 66, nf, kInk, num);
    logo(6 + textW(nf, num) + 10, 33, kXrpLogo36W, kXrpLogo36H, kXrpLogo36, kInk);
  } else {
    text(6, 66, bf, kInk, big);
  }
  text(6, 98, &FreeSans9pt7b, kPaySub, m.alert.sub);
  text(6, 126, &FreeSans9pt7b, kPayInk, "via mesh  (press to close)");
}

}  // namespace

void screenBegin(bool flip) {
  pinMode(TFT_POWER, OUTPUT);
  digitalWrite(TFT_POWER, LOW);  // power the panel
  pinMode(TFT_BACKLIGHT, OUTPUT);
  digitalWrite(TFT_BACKLIGHT, HIGH);  // dark until the first frame
  delay(20);
  g_tft.init(135, 240);
  g_tft.setRotation(flip ? 3 : 1);
  g_tft.fillScreen(kBg);
  g_c = new GFXcanvas16(W, H);
  g_c->setTextWrap(false);
  digitalWrite(TFT_BACKLIGHT, LOW);  // backlight on
}

void screenFlip(bool flip) { g_tft.setRotation(flip ? 3 : 1); }

void screenDraw(const Model &m) {
  if (!g_c) return;
  g_c->fillScreen(kBg);
  if (m.alertOn) drawAlert(m);
  else if (m.mode == Model::Price && !m.state.pairs.empty()) {
    switch (m.view) {
      case Model::VChart: drawChart(m); break;
      case Model::VPairs: drawPairs(m); break;
      case Model::VLogo: drawLogoView(m); break;
      case Model::VStatus: drawStatus(m); break;
      default: drawPrice(m); break;
    }
  }
  else if (m.mode == Model::NoLink) drawMessage("Not set up", "Connect USB and paste the", "channel link on the setup page.", kWarn);
  else if (m.mode == Model::BadLink) drawMessage("Setup problem", m.status, "Open the setup page again.", kDown);
  else drawListening(m);
  g_tft.drawRGBBitmap(0, 0, g_c->getBuffer(), W, H);
}
