// A Wi-Fi change from IoTAPS (1.0.2): a member adds a network to the board's saved
// ones, keeps only one, or removes one, from the device's Connect tab, without stranding the board.
//
// IoTAPS sends on .../wifi (QoS 1, never retained; the topic is the device's own)
//   {"schema_version":1,"id":"...","op":"add|replace|remove","ssid":"...","password_sealed":"..."}
// The password never crosses IoTAPS readable: the console seals it in the browser with the
// device's setup key (SetupCode.h; BleSetupCard fetches it the same way): AES-128-GCM with
// HKDF-SHA256(setup key, salt: the change's id, info "iotaps-wifi-change/1"), 16 bytes, a random
// 12-byte nonce, no associated data (the id is in the key). password_sealed is base64url, without
// padding, of the nonce, the ciphertext and the 16-byte tag. The board tries the network before it
// keeps it (Core: back to the one it had when IoTAPS is not reached in WIFI_CHANGE_TRIAL_MS) and
// says how it went in the attribute wifi_change_ack {"id","state","ssid"[,"reason"]}.
// Apart from the radio, so the host tests run it; the vectors are in
// tests/host/fixtures/ble_session_vectors.json ("wifi_changes").
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include "BleSession.h"

namespace iotaps {

enum class WifiChangeOp : uint8_t { Add, Replace, Remove };

struct WifiChangeOrder {
  String id, ssid, sealed;
  WifiChangeOp op = WifiChangeOp::Add;
};

const size_t WIFI_CHANGE_ID_MIN = 8, WIFI_CHANGE_ID_MAX = 64;  // [A-Za-z0-9_-]
const size_t WIFI_SEALED_MAX = 12 + 64 + BleSession::TAG;       // a nonce, the longest password, the tag

// The message, checked: schema 1, an id of WIFI_CHANGE_ID_MIN to _MAX letters, digits, "_" and
// "-", a known op, a network name of 1 to 32 bytes, and a sealed password for add and replace.
// False: not a change the board takes (it is not answered).
bool readWifiChange(JsonVariantConst message, WifiChangeOrder &out);

// The password of `order`, opened with the first of `count` setup keys that opens it (the
// secret's, and during a rotation the next one's). False: none does, or it is not well formed.
bool openWifiPassword(BleAead &aead, const WifiChangeOrder &order, const uint8_t setupKeys[][32], uint8_t count, String &password);

// base64url without padding into `out` (at most `max` bytes). False: another character, a
// length no encoding has, or too long.
bool base64UrlDecode(const char *text, uint8_t *out, size_t max, size_t &length);

}  // namespace iotaps
