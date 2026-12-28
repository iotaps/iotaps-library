// Why a Wi-Fi station link went down, as the ESP32 and ESP8266 drivers number it (the IEEE
// 802.11 reason codes, and Espressif's own from 200): a short name for the log and the
// wifi_disconnect_reason attribute (Library 1.0.2). The console turns the name into a sentence.
#pragma once
#include <Arduino.h>

#include <stdio.h>

#include "Ports.h"

namespace iotaps {

inline const char *wifiReasonName(int reason) {
  switch (reason) {
    case 1: return "unspecified";
    case 2: return "auth_expire";
    case 3: return "auth_leave";
    case 4: return "assoc_expire";   // the access point dropped an idle station
    case 5: return "assoc_toomany";  // the access point has too many stations
    case 6: return "not_authed";
    case 7: return "not_assoced";
    case 8: return "assoc_leave";
    case 15: return "4way_handshake_timeout";  // usually a wrong password
    case 16: return "group_key_update_timeout";
    case 23: return "802_1x_auth_failed";
    case 200: return "beacon_timeout";  // the signal was lost
    case 201: return "no_ap_found";
    case 202: return "auth_fail";
    case 203: return "assoc_fail";
    case 204: return "handshake_timeout";
    case 205: return "connection_fail";
    case 210: return "no_ap_found_w_compatible_security";
    case 211: return "no_ap_found_in_authmode_threshold";
    case 212: return "no_ap_found_in_rssi_threshold";
    default: return nullptr;
  }
}

// What a failed join says to the person setting the Wi-Fi up (1.0.2): the password (a handshake
// that failed, or the network's security does not fit the password given), or the network (not
// seen, or too weak). None for the rest: a lost signal, the board's own leave.
inline JoinProblem wifiReasonProblem(int reason) {
  switch (reason) {
    case 15:   // 4way_handshake_timeout
    case 202:  // auth_fail
    case 204:  // handshake_timeout
    case 210:  // no_ap_found_w_compatible_security
    case 211:  // no_ap_found_in_authmode_threshold
      return JoinProblem::WrongPassword;
    case 201:  // no_ap_found
    case 212:  // no_ap_found_in_rssi_threshold
      return JoinProblem::NotFound;
    default:
      return JoinProblem::None;
  }
}
// "no_ap_found (201)", or "reason 34" for a code without a name; empty for none (0).
inline String wifiReasonText(int reason) {
  if (reason <= 0) return String();
  const char *name = wifiReasonName(reason);
  char text[48];
  if (name != nullptr) {
    snprintf(text, sizeof(text), "%s (%d)", name, reason);
  } else {
    snprintf(text, sizeof(text), "reason %d", reason);
  }
  return String(text);
}

}  // namespace iotaps
