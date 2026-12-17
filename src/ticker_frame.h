// Ticker data frames: the compact, versioned payload that a Source ticker broadcasts on the
// Meshtastic private-app port so Display nodes can draw their own screens. Stock Meshtastic
// nodes relay these frames but do not show them. Pure C++, unit tested on the host.
//
// Layout (little endian): 'X', version, type, uint32 unix time, uint16 sequence, body.
//   State body: uint8 every_min, uint8 count, count x pair.
//     pair: uint8 label length, label, uint8 flags, uint8 decimals, float32 mid,
//           [flags & 1: int16 change x100, uint8 hours], [flags & 2: float32 hi, float32 lo]
//     Optional trailer after the pairs (older readers ignore it): uint8 count (= pair count),
//     then one string per pair: the currency symbol shown before prices ("$"), may be empty.
//   Alert body: uint8 kind, then three strings (uint8 length + bytes): title, big, sub.
// Readers skip frames with an unknown type or a newer major version.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace tf {

const uint32_t kPort = 256;  // Meshtastic PRIVATE_APP
const uint8_t kMagic = 'X';
const uint8_t kVersion = 1;
const size_t kMaxPairs = 4;
const size_t kMaxLabel = 15;
const size_t kMaxText = 40;
const size_t kMaxSymbol = 8;  // bytes, UTF-8

enum Type : uint8_t { kNone = 0, kState = 1, kAlert = 2 };
enum AlertKind : uint8_t { kPayment = 1, kLevel = 2, kOther = 0 };

struct Pair {
  std::string label;
  uint8_t decimals = 4;
  float mid = 0;
  bool hasChange = false;
  float changePct = 0;  // rounded to 0.01 on the wire
  uint8_t hours = 0;
  bool hasRange = false;
  float hi = 0, lo = 0;
  std::string symbol;  // "$", "" when not sent
};

struct State {
  uint32_t time = 0;  // unix seconds at the Source, 0 = clock not set
  uint16_t seq = 0;
  uint8_t everyMin = 0;  // the Source's send interval, so a Display can tell when data is stale
  std::vector<Pair> pairs;
};

struct Alert {
  uint32_t time = 0;
  uint16_t seq = 0;
  uint8_t kind = kOther;
  std::string title, big, sub;
};

std::vector<uint8_t> encode(const State &s);
std::vector<uint8_t> encode(const Alert &a);

// Returns kState or kAlert and fills the matching struct; kNone for anything else.
Type decode(const uint8_t *b, size_t n, State &s, Alert &a);

}  // namespace tf
