// Price math, alert history and chart buffer. Pure C++, unit tested on the host.
#pragma once
#include <stdint.h>

#include <vector>

#include "config_schema.h"

namespace price {

// Ask from the first offer of book_offers(taker_gets XRP, taker_pays IOU): quality is quote per drop.
double askFromQuality(double quality);
// Bid from the first offer of book_offers(taker_gets IOU, taker_pays XRP): quality is drops per quote unit.
double bidFromQuality(double quality);
// AMM spot: amount2 value per XRP.
double ammSpot(double amount2Value, double amountDrops);

// NaN when not finite or <= 0.
double clean(double v);
inline bool has(double v) { return v == v; }  // not NaN
// 1/v, NaN when there is no price.
double invert(double v);
// Token units per 1 XRP from a shown price, whichever way round the pair is shown.
inline double quotePerXrp(double shown, bool flip) { return flip ? invert(shown) : shown; }

enum class Source { None, Book, Amm };
const char *sourceName(Source s);

struct Mid {
  double mid;  // NaN when nothing exists
  Source source;
};

// mid by price_source: book = average of bid/ask (or the one side present); amm = amm;
// auto = book mid when both sides exist and (ask - bid) / mid <= 2%, else amm when present,
// else whatever exists. Inputs may be NaN.
Mid computeMid(double bid, double ask, double amm, PriceSource ps);

// Per-pair history: alert ring (one sample per 10 s, window_min * 6 samples, max 360)
// and chart (one sample per minute, last mid in the minute, 1440 minutes).
class PairHistory {
 public:
  static const int kChartLen = 1440;
  static const int kAlertMax = 360;

  void reset(int windowMin);
  void setWindow(int windowMin);
  // Feed a mid at time nowS (seconds, monotonic).
  void add(double mid, uint32_t nowS);
  // Percent change over the window; NaN with fewer than 2 samples.
  double pct() const;
  // True once per window when |pct| >= threshold (threshold 0 = off).
  bool checkAlert(float threshold, uint32_t nowS);

  int chartCount() const;  // committed minutes plus the current one
  float chartAt(int i) const;  // 0 = oldest
  bool chartRange(float &lo, float &hi) const;

 private:
  std::vector<float> alert_;
  int alertHead_ = 0, alertCount_ = 0, alertCap_ = 30;
  bool haveAlertT_ = false;
  uint32_t lastAlertSampleS_ = 0;
  bool firedOnce_ = false;
  uint32_t lastFireS_ = 0;
  int windowMin_ = 5;

  std::vector<float> chart_;
  int chartHead_ = 0, chartCount_ = 0;
  bool haveMinute_ = false;
  uint32_t curMinute_ = 0;
  float curMinuteVal_ = 0;
};

// Price level alert for one pair. Fires once when the mid crosses a level and re-arms
// after the price moves back past the level by kRearm (0.3%), so a price that hovers
// at the level does not fire again and again. A level of 0 is off. Changing a level
// re-arms from the current price without firing.
class LevelWatch {
 public:
  static constexpr double kRearm = 0.003;
  // +1 when mid crosses up through above, -1 when down through below, else 0.
  int check(double mid, double above, double below);

 private:
  bool init_ = false;
  double above_ = 0, below_ = 0;
  bool armAbove_ = false, armBelow_ = false;
};

// Sparkline points from the chart buffer: n points spread over the whole history,
// each the last minute of its bucket. Returns the number written (<= n).
int sparkline(const PairHistory &h, float *out, int n);

}  // namespace price
