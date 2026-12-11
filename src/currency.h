// Currency codes and XRPL classic addresses. Pure C++, unit tested on the host.
#pragma once
#include <string>

namespace currency {

// Normalizes a user-entered currency code.
//  - 3 chars from the XRPL standard set (not XRP): kept as given
//  - 4-20 printable ASCII chars: hex of the bytes, right-padded to 20 bytes, uppercase
//  - 40 hex chars, first byte not 00: uppercased
// Returns false for anything else.
bool normalize(const std::string &in, std::string &out);

// Readable name: 40-hex codes decode to ASCII (trailing 00 removed) when every byte
// is printable; otherwise the first 6 hex chars plus "...". Other codes as given.
std::string displayName(const std::string &code);

// True for a base58check-valid classic address (r..., version byte 0, 20-byte account ID).
bool isValidAddress(const std::string &addr);

// SHA-256, exposed for tests.
void sha256(const unsigned char *data, size_t len, unsigned char out[32]);

}  // namespace currency
