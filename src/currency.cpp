#include "currency.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace currency {

static const char *kStdChars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789?!@#$%^&*<>(){}[]|";
static const char *kB58 = "rpshnaf39wBUDNEGHJKLM4PQRST7VWXYZ2bcdeCg65jkm8oFqi1tuvAxyz";

static bool isHex(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return c - 'A' + 10;
}
static char upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

bool normalize(const std::string &in, std::string &out) {
  const size_t n = in.size();
  if (n == 3) {
    for (char c : in)
      if (!strchr(kStdChars, c) || c == '\0') return false;
    if (upper(in[0]) == 'X' && upper(in[1]) == 'R' && upper(in[2]) == 'P') return false;
    out = in;
    return true;
  }
  if (n == 40) {
    bool allHex = true;
    for (char c : in)
      if (!isHex(c)) allHex = false;
    if (allHex) {
      if (in[0] == '0' && in[1] == '0') return false;
      out.clear();
      for (char c : in) out += upper(c);
      return true;
    }
    return false;
  }
  if (n >= 4 && n <= 20) {
    for (char c : in)
      if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e) return false;
    static const char *hx = "0123456789ABCDEF";
    out.clear();
    for (size_t i = 0; i < 20; i++) {
      unsigned char b = i < n ? (unsigned char)in[i] : 0;
      out += hx[b >> 4];
      out += hx[b & 15];
    }
    return true;
  }
  return false;
}

std::string displayName(const std::string &code) {
  if (code.size() != 40) return code;
  for (char c : code)
    if (!isHex(c)) return code;
  std::string s;
  for (size_t i = 0; i < 40; i += 2) s += (char)(hexVal(code[i]) * 16 + hexVal(code[i + 1]));
  while (!s.empty() && s.back() == '\0') s.pop_back();
  bool printable = !s.empty();
  for (char c : s)
    if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e) printable = false;
  if (printable) return s;
  return code.substr(0, 6) + "...";
}

// ---- SHA-256 (FIPS 180-4) ----
static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void block(uint32_t h[8], const unsigned char *p) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++)
    w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) | ((uint32_t)p[i * 4 + 2] << 8) | p[i * 4 + 3];
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
  for (int i = 0; i < 64; i++) {
    uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
    uint32_t ch = (e & f) ^ (~e & g);
    uint32_t t1 = hh + S1 + ch + K[i] + w[i];
    uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
    uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
    uint32_t t2 = S0 + mj;
    hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
  }
  h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void sha256(const unsigned char *data, size_t len, unsigned char out[32]) {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  size_t i = 0;
  for (; i + 64 <= len; i += 64) block(h, data + i);
  unsigned char tail[128] = {0};
  size_t rem = len - i;
  memcpy(tail, data + i, rem);
  tail[rem] = 0x80;
  size_t tl = (rem + 9 <= 64) ? 64 : 128;
  uint64_t bits = (uint64_t)len * 8;
  for (int k = 0; k < 8; k++) tail[tl - 1 - k] = (unsigned char)(bits >> (8 * k));
  block(h, tail);
  if (tl == 128) block(h, tail + 64);
  for (int k = 0; k < 8; k++) {
    out[k * 4] = (unsigned char)(h[k] >> 24);
    out[k * 4 + 1] = (unsigned char)(h[k] >> 16);
    out[k * 4 + 2] = (unsigned char)(h[k] >> 8);
    out[k * 4 + 3] = (unsigned char)h[k];
  }
}

bool isValidAddress(const std::string &addr) {
  if (addr.size() < 25 || addr.size() > 35 || addr[0] != 'r') return false;
  // base58 decode into big-endian bytes
  std::vector<unsigned char> num;  // little-endian base256 accumulator
  for (char c : addr) {
    const char *p = strchr(kB58, c);
    if (!p || c == '\0') return false;
    int carry = (int)(p - kB58);
    for (auto &b : num) {
      carry += 58 * b;
      b = (unsigned char)(carry & 0xff);
      carry >>= 8;
    }
    while (carry) {
      num.push_back((unsigned char)(carry & 0xff));
      carry >>= 8;
    }
  }
  size_t zeros = 0;
  for (char c : addr) {
    if (c == kB58[0]) zeros++;
    else break;
  }
  std::vector<unsigned char> bytes(zeros, 0);
  bytes.insert(bytes.end(), num.rbegin(), num.rend());
  if (bytes.size() != 25 || bytes[0] != 0x00) return false;
  unsigned char h1[32], h2[32];
  sha256(bytes.data(), 21, h1);
  sha256(h1, 32, h2);
  return memcmp(h2, bytes.data() + 21, 4) == 0;
}

}  // namespace currency
