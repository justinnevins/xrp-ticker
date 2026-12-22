// Receive-only mode helpers. See feed.h.
#include "feed.h"

namespace feed {

uint32_t staleAfterS(uint8_t everyMin) { return (everyMin ? everyMin : 5) * 3u * 60u; }

void addPrice(price::PairHistory &h, double prevMid, uint32_t prevS, double mid, uint32_t nowS, uint32_t maxGapS) {
  if (price::has(price::clean(prevMid)) && nowS - prevS <= maxGapS)
    for (uint32_t t = prevS + 60; t + 60 <= nowS; t += 60) h.add(prevMid, t);
  h.add(mid, nowS);
}

int findLabel(const std::string *labels, int n, const std::string &label) {
  for (int i = 0; i < n; i++)
    if (labels[i] == label) return i;
  return -1;
}

bool Seen::check(uint32_t from, uint32_t id) {
  uint64_t k = ((uint64_t)from << 32) | id;
  for (uint64_t s : keys_)
    if (s == k) return true;
  keys_[pos_] = k;
  pos_ = (pos_ + 1) % kSize;
  return false;
}

}  // namespace feed
