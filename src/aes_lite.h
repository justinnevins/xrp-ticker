// Small AES block cipher (encrypt direction only) with CTR mode, for 128- and 256-bit keys.
// Pure C++, unit tested on the host against reference vectors.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace aes {

// In-place AES-CTR. key is 16 or 32 bytes; iv is the 16-byte initial counter block,
// incremented as a 128-bit big-endian number per block. Returns false for other key sizes.
bool ctr(const uint8_t *key, size_t keyLen, const uint8_t iv[16], uint8_t *data, size_t len);

// Encrypts one 16-byte block (exposed for the FIPS-197 test vectors).
bool encryptBlock(const uint8_t *key, size_t keyLen, const uint8_t in[16], uint8_t out[16]);

}  // namespace aes
