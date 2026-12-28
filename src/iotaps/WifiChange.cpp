// A Wi-Fi change from IoTAPS (1.0.2): see WifiChange.h.
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include "WifiChange.h"
#include <string.h>
#include "SetupCode.h"
#include "WifiList.h"

namespace iotaps {

namespace {

bool idCharacter(char c) { return isalnum((unsigned char)c) || c == '_' || c == '-'; }

int base64UrlValue(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '-') return 62;
  if (c == '_') return 63;
  return -1;
}

void wipe(void *data, size_t length) {
  volatile uint8_t *bytes = static_cast<volatile uint8_t *>(data);
  while (length--) *bytes++ = 0;
}

}  // namespace

bool readWifiChange(JsonVariantConst message, WifiChangeOrder &out) {
  if (!message.is<JsonObjectConst>() || (message["schema_version"] | 0) != 1) return false;
  const char *id = message["id"] | "";
  size_t idLength = strlen(id);
  if (idLength < WIFI_CHANGE_ID_MIN || idLength > WIFI_CHANGE_ID_MAX) return false;
  for (size_t i = 0; i < idLength; i++) {
    if (!idCharacter(id[i])) return false;
  }
  const char *op = message["op"] | "";
  if (strcmp(op, "add") == 0) {
    out.op = WifiChangeOp::Add;
  } else if (strcmp(op, "replace") == 0) {
    out.op = WifiChangeOp::Replace;
  } else if (strcmp(op, "remove") == 0) {
    out.op = WifiChangeOp::Remove;
  } else {
    return false;
  }
  const char *ssid = message["ssid"] | "";
  const char *sealed = message["password_sealed"] | "";
  if (!wifiUsable(ssid, nullptr)) return false;
  if (out.op != WifiChangeOp::Remove && sealed[0] == '\0') return false;
  out.id = id;
  out.ssid = ssid;
  out.sealed = out.op != WifiChangeOp::Remove ? sealed : "";
  return true;
}

bool base64UrlDecode(const char *text, uint8_t *out, size_t max, size_t &length) {
  length = 0;
  uint32_t bits = 0;
  int held = 0;
  size_t n = strlen(text);
  if (n % 4 == 1) return false;  // no encoding ends with one character
  for (size_t i = 0; i < n; i++) {
    int value = base64UrlValue(text[i]);
    if (value < 0) return false;
    bits = (bits << 6) | (uint32_t)value;
    held += 6;
    if (held >= 8) {
      held -= 8;
      if (length >= max) return false;
      out[length++] = (uint8_t)(bits >> held);
    }
  }
  return true;
}

bool openWifiPassword(BleAead &aead, const WifiChangeOrder &order, const uint8_t setupKeys[][32], uint8_t count, String &password) {
  static const char INFO[] = "iotaps-wifi-change/1";
  uint8_t sealed[WIFI_SEALED_MAX];
  size_t length = 0;
  if (!base64UrlDecode(order.sealed.c_str(), sealed, sizeof(sealed), length) || length < 12 + BleSession::TAG) return false;
  size_t textLength = length - 12 - BleSession::TAG;
  char text[WIFI_PASSWORD_MAX + 1];
  bool opened = false;
  for (uint8_t i = 0; i < count && !opened; i++) {
    uint8_t key[16];
    hkdfSha256((const uint8_t *)order.id.c_str(), order.id.length(), setupKeys[i], 32, (const uint8_t *)INFO, sizeof(INFO) - 1, key, 16);
    opened = aead.open(key, sealed, sealed + 12, length - 12, (uint8_t *)text);
    wipe(key, sizeof(key));
  }
  wipe(sealed, sizeof(sealed));
  if (opened) {
    text[textLength] = '\0';
    opened = strlen(text) == textLength;  // a zero byte inside is not a password
    if (opened) password = text;
  }
  wipe(text, sizeof(text));
  return opened;
}

}  // namespace iotaps
#endif
