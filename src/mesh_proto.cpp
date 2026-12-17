// Meshtastic wire format. See mesh_proto.h.
#include "mesh_proto.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "aes_lite.h"

namespace mesh {
namespace {

// ---------- protobuf reading (ChannelSet and Data) ----------

struct Reader {
  const uint8_t *p, *end;
  bool ok = true;
  bool more() const { return ok && p < end; }
  uint64_t varint() {
    uint64_t v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
      if (p >= end) {
        ok = false;
        return 0;
      }
      uint8_t b = *p++;
      v |= (uint64_t)(b & 0x7f) << shift;
      if (!(b & 0x80)) return v;
    }
    ok = false;
    return 0;
  }
  bool bytes(const uint8_t *&b, size_t &n) {
    uint64_t len = varint();
    if (!ok || len > (uint64_t)(end - p)) return ok = false;
    b = p;
    n = (size_t)len;
    p += len;
    return true;
  }
  float fixed32f() {
    if (end - p < 4) {
      ok = false;
      return 0;
    }
    uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    p += 4;
    float f;
    memcpy(&f, &u, 4);
    return f;
  }
  void skip(uint32_t wt) {
    const uint8_t *b;
    size_t n;
    switch (wt) {
      case 0: varint(); break;
      case 1: if (end - p < 8) ok = false; else p += 8; break;
      case 2: bytes(b, n); break;
      case 5: if (end - p < 4) ok = false; else p += 4; break;
      default: ok = false;
    }
  }
};

struct LoraCfg {
  bool usePreset = false;
  int preset = 0, bandwidth = 0, sf = 0, cr = 0, region = 0, hopLimit = 0, txPower = 0, channelNum = 0;
  float freqOffset = 0, overrideFreq = 0;
  bool have = false;
};

struct ChSettings {
  std::vector<uint8_t> psk;
  std::string name;
};

bool readSettings(const uint8_t *b, size_t n, ChSettings &s) {
  Reader r{b, b + n};
  while (r.more()) {
    uint64_t tag = r.varint();
    uint32_t f = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7);
    const uint8_t *v;
    size_t vn;
    if (f == 2 && wt == 2) {
      r.bytes(v, vn);
      if (r.ok) s.psk.assign(v, v + vn);
    } else if (f == 3 && wt == 2) {
      r.bytes(v, vn);
      if (r.ok) s.name.assign((const char *)v, vn);
    } else {
      r.skip(wt);
    }
  }
  return r.ok;
}

bool readLora(const uint8_t *b, size_t n, LoraCfg &c) {
  Reader r{b, b + n};
  c.have = true;
  while (r.more()) {
    uint64_t tag = r.varint();
    uint32_t f = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7);
    if (wt == 0) {
      int64_t v = (int64_t)r.varint();
      switch (f) {
        case 1: c.usePreset = v != 0; break;
        case 2: c.preset = (int)v; break;
        case 3: c.bandwidth = (int)v; break;
        case 4: c.sf = (int)v; break;
        case 5: c.cr = (int)v; break;
        case 7: c.region = (int)v; break;
        case 8: c.hopLimit = (int)v; break;
        case 10: c.txPower = (int32_t)(uint32_t)v; break;
        case 11: c.channelNum = (int)v; break;
        default: break;
      }
    } else if (wt == 5 && (f == 6 || f == 14)) {
      float v = r.fixed32f();
      if (f == 6) c.freqOffset = v; else c.overrideFreq = v;
    } else {
      r.skip(wt);
    }
  }
  return r.ok;
}

// ---------- radio tables (Meshtastic firmware values, 863-928 MHz regions only) ----------

struct RegionInfo {
  int code;
  const char *name;
  float start, end, spacing;
  int dutyPct, powerLimit;
};

const RegionInfo kRegions[] = {
    {1, "US", 902.0f, 928.0f, 0, 100, 30},        {3, "EU_868", 869.4f, 869.65f, 0, 10, 27},
    {5, "JP", 920.5f, 923.5f, 0, 100, 13},        {6, "ANZ", 915.0f, 928.0f, 0, 100, 30},
    {7, "KR", 920.0f, 923.0f, 0, 100, 23},        {8, "TW", 920.0f, 925.0f, 0, 100, 27},
    {9, "RU", 868.7f, 869.2f, 0, 100, 20},        {10, "IN", 865.0f, 867.0f, 0, 100, 30},
    {11, "NZ_865", 864.0f, 868.0f, 0, 100, 36},   {12, "TH", 920.0f, 925.0f, 0, 10, 27},
    {15, "UA_868", 868.0f, 868.6f, 0, 1, 14},     {18, "SG_923", 917.0f, 925.0f, 0, 100, 20},
    {20, "PH_868", 868.0f, 869.4f, 0, 100, 14},   {21, "PH_915", 915.0f, 918.0f, 0, 100, 24},
    {24, "KZ_863", 863.0f, 868.0f, 0, 100, 30},   {25, "NP_865", 865.0f, 868.0f, 0, 100, 30},
    {26, "BR_902", 902.0f, 907.5f, 0, 100, 30},
};

struct Preset {
  int code;
  const char *name;
  float bw;
  uint8_t sf, cr;
};

const Preset kPresets[] = {
    {0, "LongFast", 250, 11, 5},   {1, "LongSlow", 125, 12, 8},   {3, "MediumSlow", 250, 10, 5},
    {4, "MediumFast", 250, 9, 5},  {5, "ShortSlow", 250, 8, 5},   {6, "ShortFast", 250, 7, 5},
    {7, "LongMod", 125, 11, 8},    {8, "ShortTurbo", 500, 7, 5},  {9, "LongTurbo", 500, 11, 8},
};

float bwFromCode(int code) {
  switch (code) {
    case 31: return 31.25f;
    case 62: return 62.5f;
    case 200: return 203.125f;
    case 400: return 406.25f;
    case 800: return 812.5f;
    case 1600: return 1625.0f;
    default: return (float)code;
  }
}

void put32(std::vector<uint8_t> &v, uint32_t x) {
  for (int i = 0; i < 4; i++) v.push_back((uint8_t)(x >> (8 * i)));
}

void putVarint(std::vector<uint8_t> &v, uint64_t x) {
  while (x >= 0x80) {
    v.push_back((uint8_t)(x | 0x80));
    x >>= 7;
  }
  v.push_back((uint8_t)x);
}

void putBytes(std::vector<uint8_t> &v, uint32_t field, const uint8_t *b, size_t n) {
  putVarint(v, (field << 3) | 2);
  putVarint(v, n);
  v.insert(v.end(), b, b + n);
}

void putString(std::vector<uint8_t> &v, uint32_t field, const std::string &s) {
  putBytes(v, field, (const uint8_t *)s.data(), s.size());
}

}  // namespace

bool b64urlDecode(const std::string &in, std::vector<uint8_t> &out) {
  out.clear();
  uint32_t acc = 0;
  int bits = 0;
  for (char c : in) {
    int v;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '-' || c == '+') v = 62;
    else if (c == '_' || c == '/') v = 63;
    else if (c == '=') break;
    else return false;
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back((uint8_t)(acc >> bits));
    }
  }
  return !out.empty();
}

uint32_t djb2(const char *s) {
  uint32_t h = 5381;
  for (; *s; s++) h = ((h << 5) + h) + (unsigned char)*s;
  return h;
}

uint8_t channelHash(const std::string &name, const std::vector<uint8_t> &key) {
  uint8_t h = 0;
  for (unsigned char c : name) h ^= c;
  for (uint8_t b : key) h ^= b;
  return h;
}

bool parseShareUrl(const std::string &urlIn, Link &out, std::string &err, int maxPowerDbm) {
  std::string url = urlIn;
  while (!url.empty() && (url.back() == ' ' || url.back() == '\n' || url.back() == '\r')) url.pop_back();
  while (!url.empty() && url[0] == ' ') url.erase(0, 1);
  size_t hashPos = url.find('#');
  std::string b64 = hashPos == std::string::npos ? url : url.substr(hashPos + 1);
  if (hashPos == std::string::npos && url.find('/') != std::string::npos) {
    err = "Paste the channel link from the Meshtastic app (it contains a # part)";
    return false;
  }
  std::vector<uint8_t> raw;
  if (!b64urlDecode(b64, raw)) {
    err = "This does not look like a Meshtastic channel link";
    return false;
  }
  Reader r{raw.data(), raw.data() + raw.size()};
  std::vector<ChSettings> chans;
  LoraCfg lora;
  while (r.more()) {
    uint64_t tag = r.varint();
    uint32_t f = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7);
    const uint8_t *b;
    size_t n;
    if (f == 1 && wt == 2) {
      if (!r.bytes(b, n)) break;
      ChSettings s;
      if (!readSettings(b, n, s)) r.ok = false;
      chans.push_back(s);
    } else if (f == 2 && wt == 2) {
      if (!r.bytes(b, n)) break;
      if (!readLora(b, n, lora)) r.ok = false;
    } else {
      r.skip(wt);
    }
  }
  if (!r.ok) {
    err = "The channel link is damaged; copy it again from the Meshtastic app";
    return false;
  }
  if (chans.size() != 1) {
    err = "Share only the one channel the ticker should use (this link holds " + std::to_string(chans.size()) +
          ")";
    return false;
  }
  if (!lora.have || lora.region == 0) {
    err = "The link has no LoRa region; set the region on your node and share the channel again";
    return false;
  }
  const RegionInfo *reg = nullptr;
  for (const auto &x : kRegions)
    if (x.code == lora.region) reg = &x;
  if (!reg) {
    err = "This radio covers 863-928 MHz; the link's LoRa region is not supported";
    return false;
  }
  const ChSettings &cs = chans[0];
  if (cs.psk.size() != 16 && cs.psk.size() != 32) {
    err = "Use a private channel with its own key; public and default channels are not allowed";
    return false;
  }

  Radio &rd = out.radio;
  rd = Radio();
  rd.region = reg->code;
  rd.regionName = reg->name;
  rd.dutyPct = reg->dutyPct;
  if (lora.usePreset) {
    const Preset *p = nullptr;
    for (const auto &x : kPresets)
      if (x.code == lora.preset) p = &x;
    if (!p) {
      err = "The link uses a modem preset this ticker does not know";
      return false;
    }
    rd.presetName = p->name;
    rd.bwKHz = p->bw;
    rd.sf = p->sf;
    rd.cr = p->cr;
    if (lora.cr >= 5 && lora.cr <= 8) rd.cr = (uint8_t)lora.cr;
  } else {
    rd.presetName = "Custom";
    rd.bwKHz = bwFromCode(lora.bandwidth);
    rd.sf = (uint8_t)lora.sf;
    rd.cr = (uint8_t)lora.cr;
    if (rd.sf < 7 || rd.sf > 12 || rd.cr < 5 || rd.cr > 8 || rd.bwKHz < 7 || rd.bwKHz > 500) {
      err = "The link's custom radio settings are out of range for this radio";
      return false;
    }
  }
  float span = reg->end - reg->start;
  if (span < rd.bwKHz / 1000.0f) {
    err = "The link's bandwidth does not fit its region";
    return false;
  }
  uint32_t numSlots = (uint32_t)floorf(span / (reg->spacing + rd.bwKHz / 1000.0f));
  if (numSlots == 0) numSlots = 1;
  // A channel-only link does not carry the primary channel's name; when the slot is not set
  // explicitly, the node uses the hash of the default primary name (the preset name).
  uint32_t slot0 = lora.channelNum ? (uint32_t)(lora.channelNum - 1) : djb2(rd.presetName.c_str());
  slot0 %= numSlots;
  rd.slot = (int)slot0 + 1;
  rd.freqMHz = reg->start + rd.bwKHz / 2000.0f + slot0 * (rd.bwKHz / 1000.0f);
  if (lora.overrideFreq > 0) rd.freqMHz = lora.overrideFreq;
  rd.freqMHz += lora.freqOffset;

  int pw = lora.txPower;
  if (pw <= 0 || pw > reg->powerLimit) pw = reg->powerLimit;
  if (pw > maxPowerDbm) pw = maxPowerDbm;
  rd.powerDbm = (int8_t)pw;
  rd.hopLimit = (uint8_t)(lora.hopLimit >= 1 && lora.hopLimit <= 7 ? lora.hopLimit : 3);

  out.ch.key = cs.psk;
  out.ch.name = cs.name.empty() ? rd.presetName : cs.name;
  out.ch.hash = channelHash(out.ch.name, out.ch.key);
  return true;
}

std::vector<uint8_t> encodeData(uint32_t portnum, const std::vector<uint8_t> &payload) {
  std::vector<uint8_t> v;
  putVarint(v, (1 << 3) | 0);
  putVarint(v, portnum);
  putBytes(v, 2, payload.data(), payload.size());
  return v;
}

std::vector<uint8_t> encodeUser(uint32_t nodeNum, const std::string &longName, const std::string &shortName,
                                uint32_t hwModel) {
  char id[12];
  snprintf(id, sizeof(id), "!%08x", (unsigned)nodeNum);
  std::vector<uint8_t> v;
  putString(v, 1, id);
  putString(v, 2, longName);
  putString(v, 3, shortName);
  putVarint(v, (5 << 3) | 0);
  putVarint(v, hwModel);
  return v;
}

std::vector<uint8_t> buildPacket(uint32_t from, uint32_t packetId, const Channel &ch, uint8_t hopLimit,
                                 const std::vector<uint8_t> &data) {
  std::vector<uint8_t> f;
  put32(f, kBroadcast);
  put32(f, from);
  put32(f, packetId);
  uint8_t hop = hopLimit & 7;
  f.push_back((uint8_t)(hop | (hop << 5)));  // hop limit, want_ack 0, via_mqtt 0, hop start
  f.push_back(ch.hash);
  f.push_back(0);                     // next hop: none
  f.push_back((uint8_t)(from & 0xff));  // relay node: last byte of our node number
  uint8_t nonce[16] = {0};
  for (int i = 0; i < 4; i++) nonce[i] = (uint8_t)(packetId >> (8 * i));  // 64-bit id, upper half 0
  for (int i = 0; i < 4; i++) nonce[8 + i] = (uint8_t)(from >> (8 * i));
  size_t off = f.size();
  f.insert(f.end(), data.begin(), data.end());
  aes::ctr(ch.key.data(), ch.key.size(), nonce, f.data() + off, data.size());
  return f;
}

bool decodePacket(const uint8_t *f, size_t len, const Channel &ch, RxPacket &out) {
  const size_t kHdr = 16;
  if (len <= kHdr || f[13] != ch.hash || ch.key.empty()) return false;
  auto rd32 = [&](size_t o) {
    return (uint32_t)f[o] | ((uint32_t)f[o + 1] << 8) | ((uint32_t)f[o + 2] << 16) | ((uint32_t)f[o + 3] << 24);
  };
  RxPacket p;
  p.to = rd32(0);
  p.from = rd32(4);
  p.id = rd32(8);
  p.hopLimit = f[12] & 7;
  p.hopStart = (f[12] >> 5) & 7;
  uint8_t nonce[16] = {0};
  for (int i = 0; i < 4; i++) nonce[i] = (uint8_t)(p.id >> (8 * i));
  for (int i = 0; i < 4; i++) nonce[8 + i] = (uint8_t)(p.from >> (8 * i));
  std::vector<uint8_t> data(f + kHdr, f + len);
  if (!aes::ctr(ch.key.data(), ch.key.size(), nonce, data.data(), data.size())) return false;
  Reader r{data.data(), data.data() + data.size()};
  bool havePort = false;
  while (r.more()) {
    uint64_t tag = r.varint();
    uint32_t fld = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7);
    if (fld == 1 && wt == 0) {
      p.portnum = (uint32_t)r.varint();
      havePort = true;
    } else if (fld == 2 && wt == 2) {
      const uint8_t *b;
      size_t n;
      if (r.bytes(b, n)) p.payload.assign(b, b + n);
    } else {
      r.skip(wt);
    }
  }
  // A wrong key on a hash collision decrypts to noise; that almost never parses cleanly.
  if (!r.ok || !havePort || p.portnum == 0) return false;
  out = p;
  return true;
}

std::vector<uint8_t> dataPacket(uint32_t from, uint32_t packetId, const Link &l, uint32_t portnum,
                                const std::vector<uint8_t> &payload) {
  return buildPacket(from, packetId, l.ch, l.radio.hopLimit, encodeData(portnum, payload));
}

std::vector<uint8_t> textPacket(uint32_t from, uint32_t packetId, const Link &l, const std::string &text) {
  std::string t = text.size() > kMaxText ? text.substr(0, kMaxText) : text;
  std::vector<uint8_t> payload(t.begin(), t.end());
  return buildPacket(from, packetId, l.ch, l.radio.hopLimit, encodeData(kPortText, payload));
}

std::string priceLine(const std::vector<Quote> &qs) {
  std::string out;
  char b[48];
  for (const Quote &q : qs) {
    if (!(q.mid == q.mid) || q.mid <= 0) continue;
    int d = q.decimals < 0 ? 0 : (q.decimals > 8 ? 8 : q.decimals);
    std::string part = q.label;
    snprintf(b, sizeof(b), " %.*f", d, q.mid);
    part += b;
    if (q.hours > 0 && q.changePct == q.changePct) {
      snprintf(b, sizeof(b), " %+.1f%%/%dh", q.changePct, q.hours);
      part += b;
    }
    if (q.hi == q.hi && q.lo == q.lo && q.hi > 0 && q.lo > 0) {
      snprintf(b, sizeof(b), " H%.*f L%.*f", d, q.hi, d, q.lo);
      part += b;
    }
    std::string next = out.empty() ? part : out + " | " + part;
    if (next.size() > kMaxText) break;
    out = next;
  }
  return out;
}

uint32_t airtimeMs(const Radio &r, size_t len) {
  double ts = pow(2.0, r.sf) / (r.bwKHz * 1000.0);
  int de = ts > 0.016 ? 1 : 0;
  double num = 8.0 * len - 4.0 * r.sf + 28 + 16;
  double nPay = 8 + fmax(ceil(num / (4.0 * (r.sf - 2 * de))) * r.cr, 0);
  double t = (16 + 4.25) * ts + nPay * ts;
  return (uint32_t)lround(t * 1000);
}

}  // namespace mesh
