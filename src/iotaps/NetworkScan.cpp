// The networks nearby for Wi-Fi setup (1.0.2): see NetworkScan.h.
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include "NetworkScan.h"
#include <string.h>
#include "PortalHttp.h"
#include "Protocol.h"

namespace iotaps {

namespace {

// The strongest SCAN_MAX networks' indexes, strongest first: sorted by signal as they come
// (insertion sort, equal signals in the driver's order), the weakest dropped once the list is
// full. Returns how many.
size_t strongest(ScanSource &source, uint8_t order[SCAN_MAX], int signal[SCAN_MAX]) {
  size_t n = 0;
  int count = source.count();
  for (int i = 0; i < count && i < 255; i++) {
    int rssi = source.rssi(i);
    if (n == SCAN_MAX && signal[n - 1] >= rssi) continue;
    size_t at = n < SCAN_MAX ? n++ : n - 1;
    for (; at > 0 && signal[at - 1] < rssi; at--) {
      order[at] = order[at - 1];
      signal[at] = signal[at - 1];
    }
    order[at] = (uint8_t)i;
    signal[at] = rssi;
  }
  return n;
}

bool aName(const String &name) { return name.length() > 0 && name.length() <= 32; }  // not hidden, not cut

}  // namespace

void scanListJson(ScanSource &source, const char *saved, size_t limit, String &out) {
  uint8_t order[SCAN_MAX];
  int signal[SCAN_MAX];
  size_t n = strongest(source, order, signal);
  out = "[";
  String entry;
  for (size_t k = 0; k < n; k++) {
    int i = order[k];
    String name = source.ssid(i);
    if (!aName(name)) continue;
    entry = IOTAPS_FLASH_TEXT("{\"ssid\":");
    portalJsonString(entry, name.c_str());
    // The same network from a farther access point: its strongest is listed already. The quotes
    // inside a name are escaped, so {"ssid":"<name>" only ever matches that entry.
    if (strstr(out.c_str(), entry.c_str()) != nullptr) continue;
    entry += IOTAPS_FLASH_TEXT(",\"rssi\":");
    entry += signal[k];
    entry += IOTAPS_FLASH_TEXT(",\"auth\":");
    entry += (int)source.auth(i);
    entry += IOTAPS_FLASH_TEXT(",\"ch\":");
    entry += source.channel(i);
    if (saved != nullptr && name == saved) entry += IOTAPS_FLASH_TEXT(",\"saved\":true");
    entry += '}';
    size_t comma = out.length() > 1 ? 1 : 0;
    if (out.length() + comma + entry.length() + 1 > limit) break;  // the rest are weaker anyway
    if (comma) out += ',';
    out += entry;
  }
  out += ']';
}

void scanNamesJson(ScanSource &source, size_t max, size_t limit, String &out) {
  uint8_t order[SCAN_MAX];
  int signal[SCAN_MAX];
  size_t n = strongest(source, order, signal);
  uint8_t kept[SCAN_MAX];
  size_t names = 0;
  out = "[";
  String entry;
  for (size_t k = 0; k < n && names < max; k++) {
    String name = source.ssid(order[k]);
    if (!aName(name)) continue;
    bool seen = false;
    for (size_t j = 0; j < names && !seen; j++) seen = source.ssid(kept[j]) == name;
    if (seen) continue;
    entry = names > 0 ? "," : "";
    portalJsonString(entry, name.c_str());
    if (out.length() + entry.length() + 1 > limit) break;
    out += entry;
    kept[names++] = order[k];
  }
  out += ']';
}

uint8_t scanAuthOfEsp32(int mode) {
  switch (mode) {
    case 0:  // WIFI_AUTH_OPEN
    case 9:  // WIFI_AUTH_OWE: encrypted, and still no password
      return SCAN_OPEN;
    case 5:   // WIFI_AUTH_WPA2_ENTERPRISE
    case 10:  // WIFI_AUTH_WPA3_ENT_192
    case 14:  // WIFI_AUTH_WPA3_ENTERPRISE
    case 15:  // WIFI_AUTH_WPA2_WPA3_ENTERPRISE
    case 16:  // WIFI_AUTH_WPA_ENTERPRISE
      return SCAN_ENTERPRISE;
    default:
      return SCAN_PASSWORD;
  }
}

// -- The scans ----------------------------------------------------------------------------------

void NetworkScan::join(ScanUser *user) {
  for (ScanUser *u : users_) {
    if (u == user) return;
  }
  for (ScanUser *&u : users_) {
    if (u == nullptr) {
      u = user;
      return;
    }
  }
}

void NetworkScan::leave(ScanUser *user, ScanDriver &driver) {
  bool others = false;
  for (ScanUser *&u : users_) {
    if (u == user) u = nullptr;
    if (u != nullptr) others = true;
  }
  if (others) return;
  if (running_) driver.clear();
  wanted_ = running_ = retrying_ = false;
}

void NetworkScan::want() {
  if (!running_ && !retrying_) wanted_ = true;
}

void NetworkScan::step(ScanDriver &driver, unsigned long now) {
  if (running_) {
    int found = driver.complete();
    if (found == -1 && now - at_ < TIMEOUT_MS) return;  // still scanning
    running_ = false;
    if (found >= 0) {
      for (ScanUser *u : users_) {
        if (u != nullptr) u->scanned(driver.found());
      }
    } else {
      failed(now);
    }
    driver.clear();
    return;
  }
  if (retrying_) {
    if (now - at_ < RETRY_MS) return;
    retrying_ = false;
    launch(driver, now, true);
  } else if (wanted_) {
    wanted_ = false;
    launch(driver, now, false);
  }
}

void NetworkScan::launch(ScanDriver &driver, unsigned long now, bool retry) {
  retried_ = retry;
  at_ = now;
  running_ = driver.start();
  if (!running_) failed(now);
}

// The first failure of a scan asked for waits RETRY_MS for its one retry; after the second the
// list stays as it was.
void NetworkScan::failed(unsigned long now) {
  if (retried_) return;
  retried_ = true;
  retrying_ = true;
  at_ = now;
}

}  // namespace iotaps
#endif
