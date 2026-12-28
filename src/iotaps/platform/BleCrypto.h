// The sealed Bluetooth session's cipher and random numbers on the ESP32 (1.0.2): AES-128-GCM from
// the core's crypto library through its PSA interface (mbedTLS 4 in Arduino-ESP32 4.0.0, with the
// chip's AES engine where it has one), and random numbers from the chip's generator, which the
// radio Bluetooth runs on keeps truly random.
#pragma once
#include <esp_random.h>
#include <psa/crypto.h>

#include "../BleSession.h"

namespace iotaps {

class EspBleCrypto : public BleAead, public BleRandom {
 public:
  bool seal(const uint8_t key[16], const uint8_t nonce[12], const uint8_t *in, size_t length, uint8_t *out) override {
    psa_key_id_t id;
    if (!import(key, id)) return false;
    size_t written = 0;
    psa_status_t status = psa_aead_encrypt(id, PSA_ALG_GCM, nonce, 12, nullptr, 0, in, length, out, length + BleSession::TAG, &written);
    psa_destroy_key(id);
    return status == PSA_SUCCESS && written == length + BleSession::TAG;
  }
  bool open(const uint8_t key[16], const uint8_t nonce[12], const uint8_t *in, size_t length, uint8_t *out) override {
    if (length < BleSession::TAG) return false;
    psa_key_id_t id;
    if (!import(key, id)) return false;
    size_t written = 0;
    psa_status_t status = psa_aead_decrypt(id, PSA_ALG_GCM, nonce, 12, nullptr, 0, in, length, out, length - BleSession::TAG, &written);
    psa_destroy_key(id);
    return status == PSA_SUCCESS && written == length - BleSession::TAG;
  }
  void fill(uint8_t *out, size_t length) override { esp_fill_random(out, length); }

 private:
  // A volatile key for one message, destroyed after it.
  static bool import(const uint8_t key[16], psa_key_id_t &id) {
    if (psa_crypto_init() != PSA_SUCCESS) return false;
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attributes, PSA_ALG_GCM);
    psa_set_key_type(&attributes, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attributes, 128);
    return psa_import_key(&attributes, key, 16, &id) == PSA_SUCCESS;
  }
};

}  // namespace iotaps
