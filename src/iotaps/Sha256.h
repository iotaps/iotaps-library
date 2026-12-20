// SHA-256 (FIPS 180-4), the same on every board: update images are checked with it.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace iotaps {

class Sha256 {
 public:
  Sha256() { reset(); }
  void reset();
  void update(const uint8_t *data, size_t length);
  void finish(uint8_t digest[32]);
  // Lowercase hex of the digest (65 bytes with the terminator).
  void finishHex(char hex[65]);

 private:
  void block(const uint8_t *chunk);
  uint32_t state_[8];
  uint64_t bits_;
  uint8_t buffer_[64];
  size_t used_;
};

}  // namespace iotaps
