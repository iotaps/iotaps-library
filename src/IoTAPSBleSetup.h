// Wi-Fi setup over Bluetooth LE: include this beside <IoTAPS.h> and an
// ESP32 (ESP32, -S3, -C3, -C6) with no Wi-Fi in the sketch advertises "IoTAPS-<device ID>". The
// device's Connect tab in Chrome (Android or desktop, Web Bluetooth) finds it and sends the network,
// its password and the setup code (examples/BleSetup). It opens again whenever the Wi-Fi has been
// down for 5 minutes (setupAfterMs), also on a board that was online: Bluetooth leaves the radio
// to the Wi-Fi, so the board keeps trying its network meanwhile and closes Bluetooth when it is
// back. It may be used with <IoTAPSWifiSetup.h>: then the hotspot page works too, and the hotspot's
// rhythm applies (10 minutes open, 5 minutes trying). Without this header the board carries no
// Bluetooth code.
// The Bluetooth stack is large: most sketches need Tools > Partition Scheme > "Minimal SPIFFS".
#pragma once
#include "IoTAPS.h"
#if defined(ESP32)
#include "iotaps/platform/BlePortal.h"
namespace iotaps {
SetupPortal *bleSetupPortal() {
  static BlePortal portal;
  return &portal;
}
}  // namespace iotaps
#endif
