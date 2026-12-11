#include "payment.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace payment {

static const uint32_t kPartialPayment = 0x00020000;

static bool num(const char *s, double &out) {
  if (!s || !*s) return false;
  char *end = nullptr;
  double v = strtod(s, &end);
  if (end == s || *end) return false;
  if (!std::isfinite(v) || v <= 0) return false;
  out = v;
  return true;
}

// Reads an XRPL amount: a drops string or {currency, issuer, value}.
static bool amount(JsonVariantConst a, Pay &out) {
  if (a.is<const char *>()) {
    double drops;
    if (!num(a.as<const char *>(), drops)) return false;
    out.xrp = true;
    out.value = drops / 1e6;
    out.currency.clear();
    out.issuer.clear();
    return true;
  }
  if (a.is<JsonObjectConst>()) {
    const char *cur = a["currency"] | "";
    const char *iss = a["issuer"] | "";
    double v;
    if (!*cur || !*iss || !num(a["value"] | "", v)) return false;
    out.xrp = false;
    out.value = v;
    out.currency = cur;
    out.issuer = iss;
    return true;
  }
  return false;
}

bool parse(JsonVariantConst msg, const std::string &addr, Pay &out) {
  if (addr.empty()) return false;
  if (strcmp(msg["type"] | "", "transaction") != 0) return false;
  if (!(msg["validated"] | false)) return false;
  JsonVariantConst tx = msg["transaction"];
  if (tx.isNull()) tx = msg["tx_json"];  // API v2 shape
  if (!tx.is<JsonObjectConst>()) return false;
  if (strcmp(tx["TransactionType"] | "", "Payment") != 0) return false;
  if (addr != (tx["Destination"] | "")) return false;
  const char *from = tx["Account"] | "";
  if (addr == from) return false;
  JsonVariantConst meta = msg["meta"];
  const char *res = meta["TransactionResult"] | (msg["engine_result"] | "");
  if (strcmp(res, "tesSUCCESS") != 0) return false;

  Pay p;
  JsonVariantConst del = meta["delivered_amount"];
  bool ok = false;
  if (!del.isNull() && !(del.is<const char *>() && strcmp(del.as<const char *>(), "unavailable") == 0)) {
    ok = amount(del, p);
  } else {
    uint32_t flags = tx["Flags"] | 0u;
    if (flags & kPartialPayment) return false;
    JsonVariantConst amt = tx["Amount"];
    if (amt.isNull()) amt = tx["DeliverMax"];
    ok = amount(amt, p);
  }
  if (!ok) return false;
  const char *hash = tx["hash"] | (msg["hash"] | "");
  p.hash = hash;
  p.from = from;
  out = p;
  return true;
}

std::string fmtAmount(double v, int maxDec) {
  if (!std::isfinite(v)) return "--";
  if (maxDec < 0) maxDec = 0;
  if (maxDec > 8) maxDec = 8;
  char b[48];
  snprintf(b, sizeof(b), "%.*f", maxDec, v < 0 ? -v : v);
  std::string s(b);
  size_t dot = s.find('.');
  if (dot != std::string::npos) {
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
  }
  dot = s.find('.');
  std::string ip = dot == std::string::npos ? s : s.substr(0, dot);
  std::string fp = dot == std::string::npos ? "" : s.substr(dot);
  std::string grouped;
  int c = 0;
  for (int i = (int)ip.size() - 1; i >= 0; i--) {
    grouped.insert(grouped.begin(), ip[i]);
    if (++c % 3 == 0 && i > 0) grouped.insert(grouped.begin(), ',');
  }
  return (v < 0 ? "-" : "") + grouped + fp;
}

bool sameCurrency(const std::string &a, const std::string &b) {
  if (a.size() != b.size()) return false;
  if (a.size() == 40) {
    for (size_t i = 0; i < 40; i++)
      if (toupper((unsigned char)a[i]) != toupper((unsigned char)b[i])) return false;
    return true;
  }
  return a == b;
}

}  // namespace payment
