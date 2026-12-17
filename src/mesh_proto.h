// Meshtastic wire format: channel share links, radio settings, encrypted text, node-info and
// private-app packets, and decoding of received packets on one channel. Written from the public protocol docs (meshtastic.org).
// Pure C++, unit tested on the host.
#pragma once
#include <stdint.h>

#include <string>
#include <vector>

namespace mesh {

struct Channel {
  std::string name;          // as hashed: the preset name when the link leaves it empty
  std::vector<uint8_t> key;  // 16 or 32 bytes
  uint8_t hash = 0;
};

struct Radio {
  int region = 0;            // Meshtastic RegionCode
  std::string regionName;
  std::string presetName;    // "LongFast", or "Custom"
  float freqMHz = 0;
  float bwKHz = 0;
  uint8_t sf = 0, cr = 0;    // cr is the denominator: 5 = 4/5
  int8_t powerDbm = 0;
  uint8_t hopLimit = 3;
  int slot = 0;              // 1-based frequency slot
  int dutyPct = 100;         // regional duty-cycle cap
};

struct Link {
  Channel ch;
  Radio radio;
};

// Parses a channel share link (https://meshtastic.org/e/#..., with or without ?add=true,
// or the bare base64 part). The link must hold exactly one channel with its own 16- or
// 32-byte key and the LoRa settings. maxPowerDbm caps the transmit power for the board.
// On failure returns false and sets err to a sentence for the settings page.
bool parseShareUrl(const std::string &url, Link &out, std::string &err, int maxPowerDbm = 22);

// Building blocks, exposed for tests.
bool b64urlDecode(const std::string &in, std::vector<uint8_t> &out);
uint32_t djb2(const char *s);
uint8_t channelHash(const std::string &name, const std::vector<uint8_t> &key);

// Data protobuf: portnum + payload.
std::vector<uint8_t> encodeData(uint32_t portnum, const std::vector<uint8_t> &payload);
// User protobuf for NODEINFO_APP.
std::vector<uint8_t> encodeUser(uint32_t nodeNum, const std::string &longName, const std::string &shortName,
                                uint32_t hwModel);

const uint32_t kPortText = 1;
const uint32_t kPortNodeInfo = 4;
const uint32_t kHwHeltecV3 = 43;
const uint32_t kBroadcast = 0xFFFFFFFFu;

// Full radio frame: 16-byte header + AES-CTR encrypted Data. Broadcast, no ack.
std::vector<uint8_t> buildPacket(uint32_t from, uint32_t packetId, const Channel &ch, uint8_t hopLimit,
                                 const std::vector<uint8_t> &data);

// Received frame, decrypted. portnum and payload come from the Data protobuf.
struct RxPacket {
  uint32_t to = 0, from = 0, id = 0;
  uint8_t hopLimit = 0, hopStart = 0;
  uint32_t portnum = 0;
  std::vector<uint8_t> payload;
};

// Decodes a raw radio frame sent on channel ch. Returns false when the frame is too short,
// belongs to another channel (hash mismatch), or does not decrypt to a Data protobuf.
bool decodePacket(const uint8_t *frame, size_t len, const Channel &ch, RxPacket &out);

// Private-app frame helper (ticker data frames, see ticker_frame.h).
std::vector<uint8_t> dataPacket(uint32_t from, uint32_t packetId, const Link &l, uint32_t portnum,
                                const std::vector<uint8_t> &payload);

// Text frame helper.
std::vector<uint8_t> textPacket(uint32_t from, uint32_t packetId, const Link &l, const std::string &text);

// LoRa time on air in milliseconds for a frame of len bytes (explicit header, CRC on).
uint32_t airtimeMs(const Radio &r, size_t len);

// Longest text that fits one frame.
const size_t kMaxText = 200;

// One pair for the price line. NaN fields are left out.
struct Quote {
  std::string label;
  double mid = 0;
  double changePct = 0;  // over the last `hours` hours
  int hours = 0;         // 0 = no change shown
  double hi = 0, lo = 0; // NaN or 0 = no range shown
  int decimals = 4;
  std::string symbol;    // "$"; sent to display nodes, not in the text line
};

// "XRP/USD 0.7599 +3.7%/24h H0.7692 L0.7148 | XRP/EUR ..." cut at whole pairs to kMaxText.
std::string priceLine(const std::vector<Quote> &q);

}  // namespace mesh
