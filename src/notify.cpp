// Turns payments and price level crossings into bold screen alerts.
#include "notify.h"

#include <math.h>

#include <string>

#include "currency.h"
#include "display_ui.h"
#include "mesh.h"
#include "serial_cmd.h"
#include "state.h"

namespace {

const int kSeen = 8;
std::string g_seen[kSeen];  // recent payment hashes (xrpl task only, plus tests from the web task)
int g_seenNext = 0;

bool seenBefore(const std::string &hash) {
  if (hash.empty()) return false;
  for (const auto &h : g_seen)
    if (h == hash) return true;
  g_seen[g_seenNext] = hash;
  g_seenNext = (g_seenNext + 1) % kSeen;
  return false;
}

String money(const std::string &symbol, double v, int decimals) {
  char b[40];
  snprintf(b, sizeof(b), "%.*f", decimals, v);
  return String(symbol.c_str()) + b;
}

String shortAddr(const std::string &a) {
  if (a.size() <= 12) return String(a.c_str());
  return String(a.substr(0, 5).c_str()) + "..." + a.substr(a.size() - 4).c_str();
}

// Builds and queues the payment overlay. test = sample from the settings page.
void showPayment(const payment::Pay &p, bool test) {
  double minXrp;
  uint32_t timeoutS;
  bool led;
  String unit, sub;
  int decimals = 6;
  bool accept = true;
  {
    StateGuard g;
    minXrp = g_cfg.payMinXrp;
    timeoutS = (uint32_t)g_cfg.payTimeoutS;
    led = g_cfg.payLed;
    if (p.xrp) {
      unit = "XRP";
      if (!test && p.value + 1e-12 < minXrp) accept = false;
      // Value in the first pair's quote currency, when it has a price.
      if (!g_cfg.pairs.empty() && g_state.pairCount > 0 && price::has(g_state.pairs[0].mid)) {
        const PairCfg &pc = g_cfg.pairs[0];
        double v = p.value * price::quotePerXrp(g_state.pairs[0].mid, pc.flip);
        if (pc.quoteSymbol.empty())
          sub = "= " + money("", v, 2) + " " + currency::displayName(pc.currency).c_str();
        else
          sub = "= " + money(pc.quoteSymbol, v, 2);
      }
    } else {
      // Tokens only from a configured pair: anyone can send worthless look-alike tokens.
      accept = false;
      for (const PairCfg &pc : g_cfg.pairs) {
        if (pc.issuer == p.issuer && payment::sameCurrency(pc.currency, p.currency)) {
          accept = true;
          decimals = pc.decimals > 2 ? pc.decimals : 2;
          unit = currency::displayName(pc.currency).c_str();
          break;
        }
      }
    }
  }
  if (!accept) {
    xlog("payment ignored %s %s", payment::fmtAmount(p.value, 6).c_str(), p.xrp ? "XRP" : "token");
    return;
  }
  if (p.xrp && p.value >= 1000) decimals = 2;
  String big = String(payment::fmtAmount(p.value, decimals).c_str()) + " " + unit;
  if (sub.length() == 0 && !p.from.empty()) sub = "From " + shortAddr(p.from);
  displayAlert(test ? "TEST PAYMENT" : "PAYMENT RECEIVED", big, sub, timeoutS, led);
  if (!test) {
    String line = "Payment " + big;
    if (sub.startsWith("= ")) line += " " + sub;
    if (!p.from.empty()) line += " from " + shortAddr(p.from);
    meshPayment(line, big, sub);
  }
  xlog("payment %s from %s", big.c_str(), p.from.c_str());
}

}  // namespace

void notifyPayment(const payment::Pay &p) {
  if (seenBefore(p.hash)) return;
  showPayment(p, false);
}

void notifyLevel(int idx, int dir, double mid) {
  String title, big, sub;
  uint32_t timeoutS;
  bool led;
  {
    StateGuard g;
    if (idx < 0 || idx >= (int)g_cfg.pairs.size()) return;
    const PairCfg &pc = g_cfg.pairs[idx];
    timeoutS = (uint32_t)g_cfg.alertTimeoutS;
    led = g_cfg.alertLed;
    double level = dir > 0 ? pc.above : pc.below;
    title = String(pc.label.c_str()) + (dir > 0 ? " ABOVE" : " BELOW");
    big = money(pc.symbol, mid, pc.decimals);
    sub = String(dir > 0 ? "Crossed above " : "Crossed below ") + money(pc.symbol, level, pc.decimals);
  }
  displayAlert(title, big, sub, timeoutS, led);
  xlog("level %s %s", title.c_str(), big.c_str());
}

bool notifyTest(const String &what) {
  if (what == "payment") {
    payment::Pay p;
    p.xrp = true;
    p.value = 25;
    p.from = "rTestTestTestTestTestTestTest";
    showPayment(p, true);
    return true;
  }
  if (what == "price") {
    String title, big, sub;
    uint32_t timeoutS;
    bool led;
    {
      StateGuard g;
      if (g_cfg.pairs.empty()) return false;
      const PairCfg &pc = g_cfg.pairs[0];
      double mid = g_state.pairCount > 0 ? g_state.pairs[0].mid : NAN;
      timeoutS = (uint32_t)g_cfg.alertTimeoutS;
      led = g_cfg.alertLed;
      title = String(pc.label.c_str()) + " ABOVE";
      big = price::has(mid) ? money(pc.symbol, mid, pc.decimals) : String("--");
      sub = "Test alert";
    }
    displayAlert(title, big, sub, timeoutS, led);
    return true;
  }
  return false;
}
