// The Bluetooth setup service's values (1.0.2): see BleGatt.h.
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include "BleGatt.h"
#include <string.h>
#include "PortalHttp.h"
#include "Protocol.h"

namespace iotaps {

namespace {

// ,"name":"text"
void field(String &out, const char *name, const char *text) {
  out += ',';
  portalJsonString(out, name);
  out += ':';
  portalJsonString(out, text);
}

void info(const SetupInfo &board, bool identify, bool sealed, bool named, bool firmware, String &out) {
  out = IOTAPS_FLASH_TEXT("{\"proto\":");
  out += (int)BLE_PROTO;
  field(out, "device", board.device);
  if (named) field(out, "name", board.name);
  field(out, "chip", board.chip);
  if (firmware) field(out, "fw", board.firmware);
  field(out, "sdk", board.sdk);
  out += identify ? IOTAPS_FLASH_TEXT(",\"features\":[\"rescan\",\"identify\"]") : IOTAPS_FLASH_TEXT(",\"features\":[\"rescan\"]");
  out += sealed ? IOTAPS_FLASH_TEXT(",\"security\":[0,1]}") : IOTAPS_FLASH_TEXT(",\"security\":[0]}");
}

bool blank(uint8_t c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

}  // namespace

void bleInfoJson(const SetupInfo &board, bool identify, bool sealed, String &out) {
  info(board, identify, sealed, true, true, out);
  if (out.length() > BLE_VALUE_MAX) info(board, identify, sealed, false, true, out);
  if (out.length() > BLE_VALUE_MAX) info(board, identify, sealed, false, false, out);
}

void bleStatusJson(const SetupAnswer &answer, String &out, size_t limit) {
  for (int whole = 1; whole >= 0; whole--) {
    out = IOTAPS_FLASH_TEXT("{\"state\":");
    portalJsonString(out, setupStateBefore102(answer.state));
    field(out, "detail", setupStateName(answer.state));
    field(out, "message", whole ? answer.message : "");
    if (whole && answer.ssid != nullptr && answer.ssid[0] != '\0') field(out, "ssid", answer.ssid);
    if (answer.state == SetupState::Locked) {
      out += IOTAPS_FLASH_TEXT(",\"wait_s\":");
      out += answer.waitS;
    }
    if (answer.ip != nullptr && answer.ip[0] != '\0') field(out, "ip", answer.ip);
    out += '}';
    if (out.length() <= limit) return;
  }
}

void bleStatusNote(SetupState state, String &out) {
  out = IOTAPS_FLASH_TEXT("{\"state\":");
  portalJsonString(out, setupStateBefore102(state));
  out += '}';
}

void bleScanJson(bool scanning, const String &networks, String &out) {
  out = scanning ? IOTAPS_FLASH_TEXT("{\"scanning\":true,\"networks\":") : IOTAPS_FLASH_TEXT("{\"scanning\":false,\"networks\":");
  out += networks.length() > 0 ? networks : String("[]");
  out += '}';
}

void bleScanNote(bool scanning, String &out) {
  out = scanning ? IOTAPS_FLASH_TEXT("{\"scanning\":true}") : IOTAPS_FLASH_TEXT("{\"scanning\":false}");
}

BleCommand bleCommandOf(const uint8_t *data, size_t length) {
  if (data == nullptr) return BleCommand::None;
  size_t start = 0, end = length;
  while (start < end && blank(data[start])) start++;
  while (end > start && blank(data[end - 1])) end--;
  size_t n = end - start;
  const char *word = (const char *)data + start;
  if (n == 6 && memcmp(word, "rescan", 6) == 0) return BleCommand::Rescan;
  if (n == 8 && memcmp(word, "identify", 8) == 0) return BleCommand::Identify;
  return BleCommand::None;
}

}  // namespace iotaps
#endif
