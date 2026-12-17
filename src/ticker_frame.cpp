// Ticker data frames. See ticker_frame.h.
#include "ticker_frame.h"

#include <math.h>
#include <string.h>

namespace tf {
namespace {

void u8(std::vector<uint8_t> &v, uint8_t x) { v.push_back(x); }
void u16(std::vector<uint8_t> &v, uint16_t x) {
  v.push_back((uint8_t)x);
  v.push_back((uint8_t)(x >> 8));
}
void u32(std::vector<uint8_t> &v, uint32_t x) {
  for (int i = 0; i < 4; i++) v.push_back((uint8_t)(x >> (8 * i)));
}
void f32(std::vector<uint8_t> &v, float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  u32(v, u);
}
void str(std::vector<uint8_t> &v, const std::string &s, size_t max) {
  size_t n = s.size() > max ? max : s.size();
  v.push_back((uint8_t)n);
  v.insert(v.end(), s.begin(), s.begin() + n);
}

void header(std::vector<uint8_t> &v, Type t, uint32_t time, uint16_t seq) {
  u8(v, kMagic);
  u8(v, kVersion);
  u8(v, t);
  u32(v, time);
  u16(v, seq);
}

struct In {
  const uint8_t *p, *end;
  bool ok = true;
  bool need(size_t n) {
    if (!ok || (size_t)(end - p) < n) ok = false;
    return ok;
  }
  uint8_t u8() { return need(1) ? *p++ : 0; }
  uint16_t u16() {
    if (!need(2)) return 0;
    uint16_t x = (uint16_t)(p[0] | (p[1] << 8));
    p += 2;
    return x;
  }
  uint32_t u32() {
    if (!need(4)) return 0;
    uint32_t x = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    p += 4;
    return x;
  }
  float f32() {
    uint32_t u = u32();
    float f;
    memcpy(&f, &u, 4);
    return f;
  }
  std::string str(size_t max) {
    uint8_t n = u8();
    if (n > max || !need(n)) {
      ok = false;
      return "";
    }
    std::string s((const char *)p, n);
    p += n;
    return s;
  }
};

bool finite(float f) { return f == f && !isinf(f); }

}  // namespace

std::vector<uint8_t> encode(const State &s) {
  std::vector<uint8_t> v;
  header(v, kState, s.time, s.seq);
  u8(v, s.everyMin);
  size_t n = s.pairs.size() > kMaxPairs ? kMaxPairs : s.pairs.size();
  u8(v, (uint8_t)n);
  for (size_t i = 0; i < n; i++) {
    const Pair &p = s.pairs[i];
    bool ch = p.hasChange && finite(p.changePct);
    bool rg = p.hasRange && finite(p.hi) && finite(p.lo);
    str(v, p.label, kMaxLabel);
    u8(v, (uint8_t)((ch ? 1 : 0) | (rg ? 2 : 0)));
    u8(v, p.decimals);
    f32(v, p.mid);
    if (ch) {
      float c = p.changePct * 100.0f;
      if (c > 32767) c = 32767;
      if (c < -32767) c = -32767;
      u16(v, (uint16_t)(int16_t)lroundf(c));
      u8(v, p.hours);
    }
    if (rg) {
      f32(v, p.hi);
      f32(v, p.lo);
    }
  }
  bool anySym = false;
  for (size_t i = 0; i < n; i++) anySym = anySym || !s.pairs[i].symbol.empty();
  if (anySym) {
    u8(v, (uint8_t)n);
    for (size_t i = 0; i < n; i++) str(v, s.pairs[i].symbol, kMaxSymbol);
  }
  return v;
}

std::vector<uint8_t> encode(const Alert &a) {
  std::vector<uint8_t> v;
  header(v, kAlert, a.time, a.seq);
  u8(v, a.kind);
  str(v, a.title, kMaxText);
  str(v, a.big, kMaxText);
  str(v, a.sub, kMaxText);
  return v;
}

Type decode(const uint8_t *b, size_t n, State &s, Alert &a) {
  In in{b, b + n};
  if (in.u8() != kMagic) return kNone;
  if (in.u8() != kVersion) return kNone;
  uint8_t t = in.u8();
  uint32_t time = in.u32();
  uint16_t seq = in.u16();
  if (!in.ok) return kNone;
  if (t == kState) {
    State r;
    r.time = time;
    r.seq = seq;
    r.everyMin = in.u8();
    uint8_t cnt = in.u8();
    if (!in.ok || cnt > kMaxPairs) return kNone;
    for (uint8_t i = 0; i < cnt; i++) {
      Pair p;
      p.label = in.str(kMaxLabel);
      uint8_t fl = in.u8();
      p.decimals = in.u8();
      p.mid = in.f32();
      if (fl & 1) {
        p.hasChange = true;
        p.changePct = (int16_t)in.u16() / 100.0f;
        p.hours = in.u8();
      }
      if (fl & 2) {
        p.hasRange = true;
        p.hi = in.f32();
        p.lo = in.f32();
      }
      if (!in.ok || !finite(p.mid) || p.decimals > 8) return kNone;
      r.pairs.push_back(p);
    }
    // Optional symbol trailer. A bad or cut trailer only drops the symbols.
    if (in.p < in.end && in.u8() == cnt) {
      std::vector<std::string> sym;
      for (uint8_t i = 0; i < cnt; i++) sym.push_back(in.str(kMaxSymbol));
      if (in.ok)
        for (uint8_t i = 0; i < cnt; i++) r.pairs[i].symbol = sym[i];
    }
    s = r;
    return kState;
  }
  if (t == kAlert) {
    Alert r;
    r.time = time;
    r.seq = seq;
    r.kind = in.u8();
    r.title = in.str(kMaxText);
    r.big = in.str(kMaxText);
    r.sub = in.str(kMaxText);
    if (!in.ok) return kNone;
    a = r;
    return kAlert;
  }
  return kNone;
}

}  // namespace tf
