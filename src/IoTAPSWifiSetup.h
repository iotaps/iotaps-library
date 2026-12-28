// Wi-Fi setup without code: include this beside <IoTAPS.h> and a
// sketch with no Wi-Fi in it opens the WPA2 hotspot "IoTAPS-<device ID>" (its password is on the
// device's Connect tab and the Serial monitor); joining it opens the page at http://192.168.4.1
// by itself, which asks for the network, its password and the setup code (examples/WifiSetup).
// It opens again whenever the Wi-Fi has been down for 5 minutes (setupAfterMs), also on a board
// that was online and has the Wi-Fi in its sketch: the hotspot stays 10 minutes
// (IoTAPS.setConfigTimeout), then the board tries its Wi-Fi for 5 minutes, and so on
// (IoTAPS.setConfigSkipLimit stops it after so many windows). A network sent from the page wins
// over the sketch's own until another Wi-Fi is flashed. ESP32, ESP8266 and Pico W. Without this
// header the board takes its Wi-Fi only from the sketch, a saved network or the Connect tab over
// USB, only retries a lost Wi-Fi, and carries no access point code (ESP32-C3 and ESP32 with W5500
// sketches stay inside the default partition).
#pragma once
#include "IoTAPS.h"
#if defined(ESP32) || defined(ESP8266) || (defined(ARDUINO_ARCH_RP2040) && !defined(ARDUINO_ARCH_MBED))
#include "iotaps/platform/SoftApPortal.h"
namespace iotaps {
SetupPortal *wifiSetupPortal() {
  static SoftApPortal portal;
  return &portal;
}
}  // namespace iotaps
#endif
