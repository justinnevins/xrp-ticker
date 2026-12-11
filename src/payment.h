// Incoming payment detection from the XRPL transaction stream (subscribe "accounts").
// Pure C++ (ArduinoJson only), unit tested on the host.
#pragma once
#include <ArduinoJson.h>

#include <string>

namespace payment {

struct Pay {
  std::string hash;
  bool xrp = true;
  double value = 0;          // XRP (not drops) or IOU value
  std::string currency;      // "" for XRP, else the code as on the ledger
  std::string issuer;
  std::string from;
};

// True when msg is a validated, successful Payment delivered to addr from another account.
// Uses meta.delivered_amount (correct for partial payments); falls back to Amount only when
// the partial-payment flag is not set.
bool parse(JsonVariantConst msg, const std::string &addr, Pay &out);

// Plain decimal text with up to maxDec decimals, trailing zeros removed and thousands
// separated by commas: 1250.5 -> "1,250.5".
std::string fmtAmount(double v, int maxDec);

// Same code for the ledger: 3-char codes compare as given, 40-hex compare ignoring case.
bool sameCurrency(const std::string &a, const std::string &b);

}  // namespace payment
