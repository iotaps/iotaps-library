// The board's Wi-Fi scans for the setup portals (1.0.2): NetworkScan's driver on the ESP32, the
// ESP8266 and the Pico W, and the one NetworkScan the hotspot page and Bluetooth share.
#pragma once

#if defined(ESP8266)
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif

#include "../NetworkScan.h"

namespace iotaps {

class WifiScanDriver : public ScanDriver, public ScanSource {
 public:
  bool start() override {
#if defined(ESP8266)
    // A scan ends in the driver's own time: one whose portals closed meanwhile frees what it found
    // there (many networks are kilobytes of this heap).
    orphan() = false;
    WiFi.scanNetworksAsync([](int) {
      if (!orphan()) return;
      orphan() = false;
      WiFi.scanDelete();
    });
    return WiFi.scanComplete() == WIFI_SCAN_RUNNING;
#elif defined(ESP32)
    return WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING;
#else
    // The Pico's driver fills a running scan's list from its own context, and its core empties the
    // list as a scan starts: a scan that runs already is this one.
    if (WiFi.scanComplete() == -1) return true;
    return WiFi.scanNetworks(true) == -1;  // running (a name the Pico's core does not have)
#endif
  }
  int complete() override { return WiFi.scanComplete(); }
  ScanSource &found() override { return *this; }
  void clear() override {
#if defined(ESP8266)
    if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) orphan() = true;
    WiFi.scanDelete();
#elif defined(ESP32)
    WiFi.scanDelete();  // a scan still running then drops what it finds
#else
    if (WiFi.scanComplete() != -1) WiFi.scanDelete();  // what a running scan finds stays until the next one
#endif
  }

  int count() override {
    int found = WiFi.scanComplete();
    return found > 0 ? found : 0;
  }
  String ssid(int i) override { return String(WiFi.SSID(i)); }
  int rssi(int i) override { return (int)WiFi.RSSI(i); }
  int channel(int i) override { return (int)WiFi.channel(i); }
  uint8_t auth(int i) override {
#if defined(ESP32)
    return scanAuthOfEsp32((int)WiFi.encryptionType(i));
#else
    return WiFi.encryptionType(i) == ENC_TYPE_NONE ? SCAN_OPEN : SCAN_PASSWORD;  // no enterprise in their lists
#endif
  }

 private:
#if defined(ESP8266)
  static bool &orphan() {
    static bool flag = false;
    return flag;
  }
#endif
};

struct SetupScan {
  NetworkScan scan;
  WifiScanDriver wifi;
  void step() { scan.step(wifi, millis()); }
  void leave(ScanUser *user) { scan.leave(user, wifi); }
};

// One for the program: whichever portal steps it, both hear each scan.
inline SetupScan &setupScan() {
  static SetupScan shared;
  return shared;
}

}  // namespace iotaps
