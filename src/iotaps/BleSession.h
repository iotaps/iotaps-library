// The encrypted Bluetooth setup session (1.0.2): the Wi-Fi password, and every
// answer about the network, never cross the air in clear text.
//
// The board shows a fresh X25519 public key and a 16-byte nonce (its half); the console writes its
// own. Each side then has the session key: HKDF-SHA256 of the shared secret, the device's setup key
// (SetupCode.h: only the board and whoever may see the setup code in IoTAPS have it), the board's
// nonce and the console's, without a salt, info "iotaps-ble-session/1", 16 bytes for AES-128-GCM.
// The setup key makes the session the board's and the console's alone: one in the middle has
// neither. A sealed message is its counter (8 bytes, big-endian), then the ciphertext and its
// 16-byte tag; the nonce is who sealed it (1 the console, 2 the board), three zero bytes and the
// counter. Counters start at 1 and only go up: a message the board heard before is refused. The
// board's half is spent on one console, so a recorded session played back gets another key.
// Apart from the radio and the cipher, so the host tests run it: platform/BleCrypto.h gives the
// board's AES-GCM and random numbers.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace iotaps {

// AES-128-GCM with a 12-byte nonce, no associated data and a 16-byte tag.
class BleAead {
 public:
  virtual ~BleAead() {}
  // `out` takes the `length` bytes of ciphertext, then the tag.
  virtual bool seal(const uint8_t key[16], const uint8_t nonce[12], const uint8_t *in, size_t length, uint8_t *out) = 0;
  // `in` is the ciphertext and its tag (`length` counts both); `out` takes length - 16 bytes. False
  // when the tag does not check: nothing in `out` is to be used then.
  virtual bool open(const uint8_t key[16], const uint8_t nonce[12], const uint8_t *in, size_t length, uint8_t *out) = 0;
};

class BleRandom {
 public:
  virtual ~BleRandom() {}
  virtual void fill(uint8_t *out, size_t length) = 0;
};

// The session key, as both sides make it.
void bleSessionKey(const uint8_t shared[32], const uint8_t setupKey[32], const uint8_t boardNonce[16], const uint8_t consoleNonce[16],
                   uint8_t key[16]);
// A sealed message's nonce: who sealed it, three zero bytes, the counter big-endian.
void bleNonce(uint8_t who, uint64_t counter, uint8_t nonce[12]);

class BleSession {
 public:
  static const size_t PUBLIC = 32, NONCE = 16, HALF = PUBLIC + NONCE;  // a public key and a nonce
  static const size_t COUNTER = 8, TAG = 16, OVERHEAD = COUNTER + TAG;
  static const uint8_t MAX_KEYS = 2;  // the setup keys of the device's secret and of the next one
  static const uint8_t FROM_CONSOLE = 1, FROM_BOARD = 2;

  ~BleSession() { end(); }
  // A new key pair and nonce: the half the next console reads.
  void renew(BleRandom &random);
  const uint8_t *half() const { return half_; }
  // The console's half (its public key, then its nonce): a session key for each setup key the
  // board may be set up with (its secret's, and during a rotation the next secret's). False for a
  // public key of small order. The board's half is spent: renew() before the next console.
  bool accept(const uint8_t theirs[HALF], const uint8_t setupKeys[][32], uint8_t count);
  // A sealed request: its text into `out` (length - OVERHEAD bytes). False with no session, a frame
  // too short, a counter not above the last one taken, or a tag that checks with none of the keys.
  // The first request that opens fixes the key the session goes on with.
  bool open(BleAead &aead, const uint8_t *frame, size_t length, uint8_t *out);
  // An answer for the console: COUNTER + length + TAG bytes into `frame`. False before a request
  // opened.
  bool seal(BleAead &aead, const uint8_t *in, size_t length, uint8_t *frame);
  bool accepted() const { return keys_ > 0; }  // a console's half came
  bool opened() const { return chosen_ < keys_; }  // a request opened
  // Forgets the keys (wiped) and the counters; the half stays until renew().
  void end();

 private:
  uint8_t private_[32] = {};
  uint8_t half_[HALF] = {};
  uint8_t key_[MAX_KEYS][16] = {};
  uint8_t keys_ = 0, chosen_ = 0xff;
  uint64_t heard_ = 0, said_ = 0;  // the last counter taken from the console, and sent to it
};

}  // namespace iotaps
