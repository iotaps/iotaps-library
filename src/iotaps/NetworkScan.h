// The networks nearby for Wi-Fi setup (1.0.2): what the board's scans found, as the setup page
// and Bluetooth list it, and the scans themselves, one at a time and shared by both. Apart from
// the radio so the host tests run it: platform/WifiScan.h gives the board's Wi-Fi.
#pragma once
#include <Arduino.h>

namespace iotaps {

// What a scan found, as the driver gives it: a name ("" a hidden network), its signal, whether it
// takes a password, its channel.
enum ScanAuth : uint8_t { SCAN_OPEN = 0, SCAN_PASSWORD = 1, SCAN_ENTERPRISE = 2 };  // enterprise: a sign-in the board cannot do
class ScanSource {
 public:
  virtual ~ScanSource() {}
  virtual int count() = 0;
  virtual String ssid(int i) = 0;
  virtual int rssi(int i) = 0;
  virtual uint8_t auth(int i) = 0;
  virtual int channel(int i) = 0;
};

// The list the setup page (and Bluetooth) shows: [{"ssid","rssi","auth","ch"[,"saved":true]}],
// strongest first, each name once (its strongest), hidden networks and names over 32 bytes left
// out, as many as fit in `limit` bytes; `saved`: the network the board keeps.
void scanListJson(ScanSource &source, const char *saved, size_t limit, String &out);
const size_t SCAN_MAX = 32;           // networks looked at: the strongest
const size_t SCAN_PAGE_LIMIT = 1536;  // bytes of list for the page (about 20 networks)
const size_t SCAN_BLE_LIMIT = 480;    // bytes of list in one Bluetooth value (at most 512)
// The names alone, ["home","office"], in the same order and with the same names left out: at most
// `max` of them within `limit` bytes. What Bluetooth listed before 1.0.2, for the consoles of then.
void scanNamesJson(ScanSource &source, size_t max, size_t limit, String &out);

// An ESP32 network's authentication mode (the IDF's wifi_auth_mode_t) as a ScanAuth. By number:
// the IDF keeps the numbers of the modes it drops, and names its newer ones only from IDF 5.
uint8_t scanAuthOfEsp32(int mode);

// The radio's scans, as NetworkScan runs them.
class ScanDriver {
 public:
  virtual ~ScanDriver() {}
  virtual bool start() = 0;         // an asynchronous scan; false: it did not start
  virtual int complete() = 0;       // -1 while it runs, then the networks found; below -1 failed
  virtual ScanSource &found() = 0;  // what it found, until clear()
  virtual void clear() = 0;         // frees what it found (a scan still running is let finish)
};

// A setup portal that lists the networks nearby: it hears each scan before what it found is freed.
class ScanUser {
 public:
  virtual ~ScanUser() {}
  virtual void scanned(ScanSource &found) = 0;
};

// One scan at a time for the setup portals that are open: the hotspot page and Bluetooth hear the
// same scan. One starts at the next step after it was asked for (a portal opening, Rescan, a page
// whose list is old). The portals step it from poll(), which Core does not call while the board
// tries a network, so no scan cuts a try short (on the ESP8266 a scan drops a station that is
// joining). A scan that does not start or fails (the station was busy) is tried again RETRY_MS
// later, once; one with no word after TIMEOUT_MS has failed.
class NetworkScan {
 public:
  static const unsigned long RETRY_MS = 5000;
  static const unsigned long TIMEOUT_MS = 20000;
  void join(ScanUser *user);
  // The last portal to leave ends the scanning, and what a scan still finds is freed.
  void leave(ScanUser *user, ScanDriver &driver);
  // None starts while one runs or waits to be tried again: that one's list is as new.
  void want();
  void step(ScanDriver &driver, unsigned long now);
  bool busy() const { return wanted_ || running_ || retrying_; }  // a newer list is on its way

 private:
  void launch(ScanDriver &driver, unsigned long now, bool retry);
  void failed(unsigned long now);
  static const uint8_t USERS = 2;
  ScanUser *users_[USERS] = {nullptr, nullptr};
  bool wanted_ = false, running_ = false, retrying_ = false, retried_ = false;
  unsigned long at_ = 0;  // when the scan started, or failed (for its retry)
};

}  // namespace iotaps
