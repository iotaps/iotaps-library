// Curve25519, after TweetNaCl (Bernstein, van Gastel, Janssen, Lange, Schwabe, Smetsers; public
// domain), with a compact footprint: the Ed25519 signature check, so an update over the air is
// booted only when the platform signed it (Ota.cpp; verification only), and X25519 for the
// encrypted Bluetooth setup session (BleSession.h, 1.0.2). Constants are derived from RFC 8032,
// RFC 7748 and FIPS 180-4.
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
// X25519 (RFC 7748): `out` is `scalar` (clamped) times the point whose u-coordinate is `point`,
// both little-endian. False when that is all zeros: `point` has a small order, and there is no
// shared secret to use.
bool x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
// The public key of the private `scalar`: scalar times the base point (u = 9).
void x25519Base(uint8_t out[32], const uint8_t scalar[32]);

}  // namespace iotaps
