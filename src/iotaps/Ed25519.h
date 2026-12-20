// Ed25519 signature check: an update over the air is booted only when the platform
// signed it (Ota.cpp). Verification only, after TweetNaCl (Bernstein, van Gastel, Janssen,
// Lange, Schwabe, Smetsers; public domain): compact footprint suited for OTA verification.
// Constants are derived from RFC 8032 / FIPS 180-4 definitions.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace iotaps {

class Sha512 {
 public:
  Sha512();
  void update(const uint8_t *data, size_t length);
  void finish(uint8_t out[64]);

 private:
  void block(const uint8_t *data);
  uint64_t state_[8];
  uint8_t buffer_[128];
  size_t used_ = 0;
  uint64_t total_ = 0;
};

// True when `signature` (R || S) over `message` checks with `publicKey`.
bool ed25519Verify(const uint8_t signature[64], const uint8_t *message, size_t length, const uint8_t publicKey[32]);

}  // namespace iotaps
