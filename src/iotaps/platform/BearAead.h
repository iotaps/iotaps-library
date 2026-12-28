// AES-128-GCM from the core's BearSSL (1.0.2, a Wi-Fi change's sealed password) on the ESP8266
// and the Pico W, whose TLS is BearSSL already: constant-time AES and GHASH, no associated data.
// The key schedule and GCM's state (about 350 bytes) are made for each message and wiped after it,
// so they take no RAM until a change comes.
#pragma once
#include <bearssl/bearssl.h>
#include <new>
#include <string.h>
#include "../BleSession.h"
namespace iotaps {
class BearAead : public BleAead {
 public:
  bool seal(const uint8_t key[16], const uint8_t nonce[12], const uint8_t *in, size_t length, uint8_t *out) override {
    Run *run = start(key, nonce);
    if (run == nullptr) return false;
    memmove(out, in, length);
    br_gcm_run(&run->gcm, 1, out, length);
    br_gcm_get_tag(&run->gcm, out + length);
    end(run);
    return true;
  }
  bool open(const uint8_t key[16], const uint8_t nonce[12], const uint8_t *in, size_t length, uint8_t *out) override {
    if (length < BleSession::TAG) return false;
    Run *run = start(key, nonce);
    if (run == nullptr) return false;
    size_t text = length - BleSession::TAG;
    memmove(out, in, text);
    br_gcm_run(&run->gcm, 0, out, text);
    bool fine = br_gcm_check_tag(&run->gcm, in + text) == 1;
    end(run);
    if (!fine) memset(out, 0, text);
    return fine;
  }

 private:
  struct Run {
    br_aes_ct_ctr_keys aes;
    br_gcm_context gcm;
  };
  static Run *start(const uint8_t key[16], const uint8_t nonce[12]) {
    Run *run = new (std::nothrow) Run;
    if (run == nullptr) return nullptr;
    br_aes_ct_ctr_init(&run->aes, key, 16);
    br_gcm_init(&run->gcm, &run->aes.vtable, br_ghash_ctmul32);
    br_gcm_reset(&run->gcm, nonce, 12);
    br_gcm_flip(&run->gcm);
    return run;
  }
  static void end(Run *run) {
    volatile uint8_t *bytes = reinterpret_cast<volatile uint8_t *>(run);
    for (size_t i = 0; i < sizeof(Run); i++) bytes[i] = 0;  // the key schedule
    delete run;
  }
};
}  // namespace iotaps
