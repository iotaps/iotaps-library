// What a board's Wi-Fi and Bluetooth setup is opened with (IoTAPS Library 1.0.2):
// see SetupCode.h.
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include "SetupCode.h"

#include <stdio.h>
#include <string.h>

namespace iotaps {

const char HOTSPOT_ALPHABET[33] = "0123456789abcdefghjkmnpqrstvwxyz";

namespace {
const size_t BLOCK = 64;  // SHA-256's block

void wipe(void *data, size_t length) {
  volatile uint8_t *bytes = static_cast<volatile uint8_t *>(data);
  while (length--) *bytes++ = 0;
}
}  // namespace

HmacSha256::HmacSha256(const uint8_t *key, size_t length) {
  uint8_t pad[BLOCK];
  memset(pad, 0, sizeof(pad));
  if (length > BLOCK) {
    Sha256 shortened;
    shortened.update(key, length);
    shortened.finish(pad);
  } else if (length > 0) {
    memcpy(pad, key, length);
  }
  for (size_t i = 0; i < BLOCK; i++) pad[i] ^= 0x36;
  inner_.update(pad, BLOCK);
  for (size_t i = 0; i < BLOCK; i++) pad[i] ^= 0x36 ^ 0x5c;
  outer_.update(pad, BLOCK);
  wipe(pad, sizeof(pad));
}

void HmacSha256::finish(uint8_t mac[32]) {
  uint8_t inner[32];
  inner_.finish(inner);
  outer_.update(inner, sizeof(inner));
  outer_.finish(mac);
  wipe(inner, sizeof(inner));
}

bool hkdfSha256(const uint8_t *salt, size_t saltLength, const uint8_t *ikm, size_t ikmLength, const uint8_t *info,
                size_t infoLength, uint8_t *out, size_t outLength) {
  if (outLength > 255 * 32) return false;
  // Extract: no salt is HashLen zeros, which HMAC pads to the same key as no key at all.
  uint8_t prk[32];
  {
    HmacSha256 extract(salt, salt != nullptr ? saltLength : 0);
    extract.update(ikm, ikmLength);
    extract.finish(prk);
  }
  // Expand: T(n) = HMAC(PRK, T(n-1) | info | n).
  uint8_t block[32];
  size_t done = 0;
  for (uint8_t counter = 1; done < outLength; counter++) {
    HmacSha256 expand(prk, sizeof(prk));
    if (counter > 1) expand.update(block, sizeof(block));
    if (infoLength > 0) expand.update(info, infoLength);
    expand.update(&counter, 1);
    expand.finish(block);
    size_t take = outLength - done < sizeof(block) ? outLength - done : sizeof(block);
    memcpy(out + done, block, take);
    done += take;
  }
  wipe(prk, sizeof(prk));
  wipe(block, sizeof(block));
  return true;
}

void setupCodeOf(const char *secret, char out[SETUP_CODE_LENGTH + 1]) {
  static const char PREFIX[] = "iotaps-setup:";
  uint32_t hash = 2166136261u;
  for (const char *c = PREFIX; *c; c++) hash = (hash ^ (uint8_t)*c) * 16777619u;
  for (const char *c = secret != nullptr ? secret : ""; *c; c++) hash = (hash ^ (uint8_t)*c) * 16777619u;
  snprintf(out, SETUP_CODE_LENGTH + 1, "%06lu", (unsigned long)(hash % 1000000UL));
}

namespace {
void derive(const char *secret, const char *label, uint8_t *out, size_t length) {
  const char *text = secret != nullptr ? secret : "";
  hkdfSha256(nullptr, 0, (const uint8_t *)text, strlen(text), (const uint8_t *)label, strlen(label), out, length);
}
}  // namespace

void hotspotPasswordOf(const char *secret, char out[HOTSPOT_PASSWORD_LENGTH + 1]) {
  uint8_t bytes[HOTSPOT_PASSWORD_LENGTH];
  derive(secret, "iotaps-hotspot/1", bytes, sizeof(bytes));
  for (size_t i = 0; i < HOTSPOT_PASSWORD_LENGTH; i++) out[i] = HOTSPOT_ALPHABET[bytes[i] % 32];
  out[HOTSPOT_PASSWORD_LENGTH] = '\0';
  wipe(bytes, sizeof(bytes));
}

void setupKeyOf(const char *secret, uint8_t out[SETUP_KEY_LENGTH]) { derive(secret, "iotaps-setup-key/1", out, SETUP_KEY_LENGTH); }

bool sameSetupCode(const char *given, const char *expected) {
  if (given == nullptr || expected == nullptr) return false;
  uint8_t difference = 0;
  bool ended = false;
  for (size_t i = 0; i < SETUP_CODE_LENGTH; i++) {
    char typed = ended ? '\0' : given[i];
    if (typed == '\0') ended = true;
    difference |= (uint8_t)(typed ^ expected[i]);
  }
  if (!ended && given[SETUP_CODE_LENGTH] != '\0') difference |= 1;  // more than 6 characters
  return difference == 0;
}

}  // namespace iotaps
#endif
