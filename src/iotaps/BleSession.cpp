// The encrypted Bluetooth setup session (1.0.2): see BleSession.h.
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include "BleSession.h"
#include <string.h>
#include "Ed25519.h"
#include "SetupCode.h"

namespace iotaps {

namespace {

void wipe(void *data, size_t length) {
  volatile uint8_t *bytes = static_cast<volatile uint8_t *>(data);
  while (length--) *bytes++ = 0;
}

uint64_t counterOf(const uint8_t *frame) {
  uint64_t counter = 0;
  for (size_t i = 0; i < BleSession::COUNTER; i++) counter = (counter << 8) | frame[i];
  return counter;
}

void putCounter(uint64_t counter, uint8_t *frame) {
  for (size_t i = 0; i < BleSession::COUNTER; i++) frame[i] = (uint8_t)(counter >> (8 * (BleSession::COUNTER - 1 - i)));
}

}  // namespace

void bleSessionKey(const uint8_t shared[32], const uint8_t setupKey[32], const uint8_t boardNonce[16], const uint8_t consoleNonce[16],
                   uint8_t key[16]) {
  static const char INFO[] = "iotaps-ble-session/1";
  uint8_t ikm[32 + 32 + 16 + 16];
  memcpy(ikm, shared, 32);
  memcpy(ikm + 32, setupKey, 32);
  memcpy(ikm + 64, boardNonce, 16);
  memcpy(ikm + 80, consoleNonce, 16);
  hkdfSha256(nullptr, 0, ikm, sizeof(ikm), (const uint8_t *)INFO, sizeof(INFO) - 1, key, 16);
  wipe(ikm, sizeof(ikm));
}

void bleNonce(uint8_t who, uint64_t counter, uint8_t nonce[12]) {
  nonce[0] = who;
  nonce[1] = nonce[2] = nonce[3] = 0;
  putCounter(counter, nonce + 4);
}

void BleSession::renew(BleRandom &random) {
  random.fill(private_, sizeof(private_));
  x25519Base(half_, private_);
  random.fill(half_ + PUBLIC, NONCE);
}

bool BleSession::accept(const uint8_t theirs[HALF], const uint8_t setupKeys[][32], uint8_t count) {
  end();
  uint8_t shared[32];
  bool fine = x25519(shared, private_, theirs);
  if (fine) {
    if (count > MAX_KEYS) count = MAX_KEYS;
    for (uint8_t i = 0; i < count; i++) bleSessionKey(shared, setupKeys[i], half_ + PUBLIC, theirs + PUBLIC, key_[i]);
    keys_ = count;
  }
  wipe(shared, sizeof(shared));
  wipe(private_, sizeof(private_));  // spent: this half takes no other console
  return fine && keys_ > 0;
}

bool BleSession::open(BleAead &aead, const uint8_t *frame, size_t length, uint8_t *out) {
  if (keys_ == 0 || frame == nullptr || length < OVERHEAD) return false;
  uint64_t counter = counterOf(frame);
  if (counter <= heard_) return false;  // heard before, or played back out of order
  uint8_t nonce[12];
  bleNonce(FROM_CONSOLE, counter, nonce);
  for (uint8_t i = 0; i < keys_; i++) {
    if (chosen_ < keys_ && i != chosen_) continue;
    if (!aead.open(key_[i], nonce, frame + COUNTER, length - COUNTER, out)) continue;
    chosen_ = i;
    heard_ = counter;
    return true;
  }
  wipe(out, length - OVERHEAD);
  return false;
}

bool BleSession::seal(BleAead &aead, const uint8_t *in, size_t length, uint8_t *frame) {
  if (!opened()) return false;
  uint64_t counter = said_ + 1;
  uint8_t nonce[12];
  bleNonce(FROM_BOARD, counter, nonce);
  putCounter(counter, frame);
  if (!aead.seal(key_[chosen_], nonce, in, length, frame + COUNTER)) return false;
  said_ = counter;
  return true;
}

void BleSession::end() {
  wipe(key_, sizeof(key_));
  keys_ = 0;
  chosen_ = 0xff;
  heard_ = said_ = 0;
}

}  // namespace iotaps
#endif
