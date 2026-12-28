// What a board's Wi-Fi and Bluetooth setup is opened with (IoTAPS Library 1.0.2), all
// from the device's secret, so IoTAPS shows the same on the device's Connect tab. The backend
// computes them in api/device_secrets.py; tests/host/fixtures/setup_vectors.json pins both.
//
//   setup code        6 digits: FNV-1a (32-bit) of "iotaps-setup:" + the secret, modulo 1,000,000
//                     (the code of older boards, unchanged, so they and the console still agree)
//   hotspot password  8 characters for the WPA2 hotspot: HKDF-SHA256 of the secret (no salt, info
//                     "iotaps-hotspot/1"), each byte modulo 32 in Crockford's lowercase alphabet
//   setup key         32 bytes for the encrypted Bluetooth session: HKDF-SHA256 of the secret (no
//                     salt, info "iotaps-setup-key/1")
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "Sha256.h"

namespace iotaps {

const size_t SETUP_CODE_LENGTH = 6;
const size_t HOTSPOT_PASSWORD_LENGTH = 8;
const size_t SETUP_KEY_LENGTH = 32;
// Crockford's base32, lowercase: no i, l, o or u, so nothing reads as something else.
extern const char HOTSPOT_ALPHABET[33];

// HMAC-SHA256 (RFC 2104), fed in pieces.
class HmacSha256 {
 public:
  HmacSha256(const uint8_t *key, size_t length);
  void update(const uint8_t *data, size_t length) { inner_.update(data, length); }
  void finish(uint8_t mac[32]);

 private:
  Sha256 inner_, outer_;
};

// HKDF-SHA256 (RFC 5869): `outLength` bytes, at most 255 * 32; false for more.
bool hkdfSha256(const uint8_t *salt, size_t saltLength, const uint8_t *ikm, size_t ikmLength, const uint8_t *info,
                size_t infoLength, uint8_t *out, size_t outLength);

void setupCodeOf(const char *secret, char out[SETUP_CODE_LENGTH + 1]);
void hotspotPasswordOf(const char *secret, char out[HOTSPOT_PASSWORD_LENGTH + 1]);
void setupKeyOf(const char *secret, uint8_t out[SETUP_KEY_LENGTH]);

// Whether `given` is the 6-digit `expected`, comparing every place whatever was typed, so the time
// it takes says nothing about how much of a guess was right.
bool sameSetupCode(const char *given, const char *expected);

}  // namespace iotaps
