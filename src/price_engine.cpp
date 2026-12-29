#include "price_engine.h"

#include <cmath>

namespace price {

static const double kNaN = NAN;

double clean(double v) { return (std::isfinite(v) && v > 0) ? v : kNaN; }
double invert(double v) { return has(clean(v)) ? clean(1.0 / v) : kNaN; }
double askFromQuality(double q) { return clean(q * 1e6); }
double bidFromQuality(double q) { return clean(q > 0 ? 1e6 / q : kNaN); }
double ammSpot(double amount2Value, double amountDrops) {
  return clean(amountDrops > 0 ? amount2Value / (amountDrops / 1e6) : kNaN);
}

const char *sourceName(Source s) {
  switch (s) {
    case Source::Book: return "book";
    case Source::Amm: return "amm";
    default: return "none";
  }
}

static Mid bookMid(double bid, double ask) {
  if (has(bid) && has(ask)) return {(bid + ask) / 2, Source::Book};
  if (has(bid)) return {bid, Source::Book};
  if (has(ask)) return {ask, Source::Book};
  return {kNaN, Source::None};
}

Mid computeMid(double bid, double ask, double amm, PriceSource ps) {
  bid = clean(bid);
  ask = clean(ask);
  amm = clean(amm);
  switch (ps) {
    case PriceSource::Book: return bookMid(bid, ask);
    case PriceSource::Amm:
      return has(amm) ? Mid{amm, Source::Amm} : Mid{kNaN, Source::None};
    default: {
      if (has(bid) && has(ask)) {
        double m = (bid + ask) / 2;
        if ((ask - bid) / m <= 0.02) return {m, Source::Book};
      }
      if (has(amm)) return {amm, Source::Amm};
      return bookMid(bid, ask);
    }
  }
}

void PairHistory::reset(int windowMin) {
  alertHead_ = alertCount_ = 0;
  haveAlertT_ = false;
  firedOnce_ = false;
  chart_.assign(kChartLen, 0.0f);
  chartHead_ = chartCount_ = 0;
  haveMinute_ = false;
  setWindow(windowMin);
}

void PairHistory::setWindow(int windowMin) {
  if (windowMin < 1) windowMin = 1;
  if (windowMin > 60) windowMin = 60;
  int cap = windowMin * 6;
  if (cap > kAlertMax) cap = kAlertMax;
  if (cap != alertCap_ || alert_.empty()) {
    alertCap_ = cap;
    alert_.assign(cap, 0.0f);
    alertHead_ = alertCount_ = 0;
  }
  windowMin_ = windowMin;
}

void PairHistory::add(double mid, uint32_t nowS) {
  if (!has(clean(mid))) return;
  if (chart_.empty()) reset(windowMin_);
  // Alert ring: one sample per 10 s.
  if (!haveAlertT_ || nowS - lastAlertSampleS_ >= 10) {
    alert_[(alertHead_ + alertCount_) % alertCap_] = (float)mid;
    if (alertCount_ < alertCap_) alertCount_++;
    else alertHead_ = (alertHead_ + 1) % alertCap_;
    lastAlertSampleS_ = nowS;
    haveAlertT_ = true;
  }
  // Chart: last mid of each minute.
  uint32_t minute = nowS / 60;
  if (haveMinute_ && minute != curMinute_) {
    chart_[(chartHead_ + chartCount_) % kChartLen] = curMinuteVal_;
    if (chartCount_ < kChartLen) chartCount_++;
    else chartHead_ = (chartHead_ + 1) % kChartLen;
  }
  curMinute_ = minute;
  curMinuteVal_ = (float)mid;
  haveMinute_ = true;
}

double PairHistory::pct() const {
  if (alertCount_ < 2) return kNaN;
  float oldest = alert_[alertHead_];
  float newest = alert_[(alertHead_ + alertCount_ - 1) % alertCap_];
  if (oldest <= 0) return kNaN;
  return ((double)newest - oldest) / oldest * 100.0;
}

bool PairHistory::checkAlert(float threshold, uint32_t nowS) {
  if (threshold <= 0) return false;
  double p = pct();
  if (!has(p) || std::fabs(p) < threshold) return false;
  if (firedOnce_ && nowS - lastFireS_ < (uint32_t)windowMin_ * 60) return false;
  firedOnce_ = true;
  lastFireS_ = nowS;
  return true;
}

int PairHistory::chartCount() const { return chartCount_ + (haveMinute_ ? 1 : 0) > kChartLen ? kChartLen : chartCount_ + (haveMinute_ ? 1 : 0); }

float PairHistory::chartAt(int i) const {
  int n = chartCount();
  if (i < 0 || i >= n) return 0;
  if (haveMinute_ && i == n - 1) return curMinuteVal_;
  int skip = (chartCount_ + (haveMinute_ ? 1 : 0) > kChartLen) ? 1 : 0;  // drop oldest when full
  return chart_[(chartHead_ + i + skip) % kChartLen];
}

bool PairHistory::chartRange(float &lo, float &hi) const {
  int n = chartCount();
  if (n < 1) return false;
  lo = hi = chartAt(0);
  for (int i = 1; i < n; i++) {
    float v = chartAt(i);
    if (v < lo) lo = v;
    if (v > hi) hi = v;
  }
  return true;
}

int LevelWatch::check(double mid, double above, double below) {
  if (!has(mid)) return 0;
  if (!init_ || above != above_ || below != below_) {
    init_ = true;
    above_ = above;
    below_ = below;
    armAbove_ = above > 0 && mid < above;
    armBelow_ = below > 0 && mid > below;
    return 0;
  }
  int r = 0;
  if (above > 0) {
    if (armAbove_ && mid >= above) {
      armAbove_ = false;
      r = 1;
    } else if (!armAbove_ && mid < above * (1 - kRearm)) {
      armAbove_ = true;
    }
  }
  if (below > 0) {
    if (armBelow_ && mid <= below) {
      armBelow_ = false;
      if (r == 0) r = -1;
    } else if (!armBelow_ && mid > below * (1 + kRearm)) {
      armBelow_ = true;
    }
  }
  return r;
}

int sparkline(const PairHistory &h, float *out, int n) {
  int cnt = h.chartCount();
  if (n <= 0 || cnt <= 0) return 0;
  if (cnt <= n) {
    for (int i = 0; i < cnt; i++) out[i] = h.chartAt(i);
    return cnt;
  }
  for (int i = 0; i < n; i++) {
    long idx = (long)(i + 1) * cnt / n - 1;
    out[i] = h.chartAt((int)idx);
  }
  return n;
}

}  // namespace price
