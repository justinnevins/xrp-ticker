// Receive-only mode: turns state frames heard on the mesh into pairs and price history.
// Pure C++, unit tested on the host.
#pragma once
#include <stdint.h>

#include <string>

#include "price_engine.h"

namespace feed {

// Data is stale after three missed send intervals. everyMin 0 (not sent) counts as 5.
uint32_t staleAfterS(uint8_t everyMin);

// Adds a received price at nowS. The chart holds one value per minute, so the minutes since
// the previous price are filled with that price, unless the gap is longer than maxGapS
// (an outage is left out rather than drawn as a flat line).
void addPrice(price::PairHistory &h, double prevMid, uint32_t prevS, double mid, uint32_t nowS, uint32_t maxGapS);

// Index of label in labels[0..n), or -1.
int findLabel(const std::string *labels, int n, const std::string &label);

// Recently seen (from, id) pairs: relayed copies of one packet arrive more than once.
class Seen {
 public:
  bool check(uint32_t from, uint32_t id);  // true when already seen, else records it

 private:
  static const int kSize = 16;
  uint64_t keys_[kSize] = {};
  int pos_ = 0;
};

}  // namespace feed
