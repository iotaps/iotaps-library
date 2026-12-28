// Several Wi-Fi networks (1.0.2): see WifiList.h.
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include "WifiList.h"
#include <string.h>

namespace iotaps {

bool wifiUsable(const char *ssid, const char *password) {
  if (ssid == nullptr || ssid[0] == '\0' || strlen(ssid) > WIFI_SSID_MAX) return false;
  return password == nullptr || strlen(password) <= WIFI_PASSWORD_MAX;
}

bool WifiList::read(JsonVariantConst record) {
  clear();
  aside = false;
  over = "";
  if (!record.is<JsonObjectConst>()) return false;
  over = (const char *)(record["over"] | "");
  JsonArrayConst networks = record["networks"].as<JsonArrayConst>();
  if (!networks.isNull()) {
    for (JsonObjectConst network : networks) {
      if (count_ >= WIFI_SAVED_MAX) break;
      const char *ssid = network["ssid"] | "";
      const char *password = network["password"] | "";
      if (!wifiUsable(ssid, password) || find(ssid) >= 0) continue;  // a record that went wrong: what can be used
      networks_[count_].ssid = ssid;
      networks_[count_].password = password;
      count_++;
    }
    aside = record["aside"] | false;
    return true;
  }
  // 1.0.1's record: one network, or the sketch's set aside.
  aside = record["forgotten"] | false;
  const char *ssid = record["ssid"] | "";
  const char *password = record["password"] | "";
  if (!aside && wifiUsable(ssid, password)) {
    networks_[0].ssid = ssid;
    networks_[0].password = password;
    count_ = 1;
  }
  return true;
}

bool WifiList::write(JsonDocument &record) const {
  record.clear();
  if (count_ == 0 && !aside) return false;
  if (count_ > 0) {
    record["ssid"] = networks_[0].ssid;
    record["password"] = networks_[0].password;
  } else {
    record["ssid"] = "";
    record["forgotten"] = true;  // 1.0.1's word: setup opens at boot
  }
  if (over.length() > 0) record["over"] = over;
  // One network alone is 1.0.1's record, as before.
  if (count_ > 1 || (count_ == 1 && aside)) {
    JsonArray list = record["networks"].to<JsonArray>();
    for (uint8_t i = 0; i < count_; i++) {
      JsonObject network = list.add<JsonObject>();
      network["ssid"] = networks_[i].ssid;
      network["password"] = networks_[i].password;
    }
    if (aside) record["aside"] = true;  // not "forgotten": 1.0.1 would then leave the first network out
  }
  return true;
}

bool WifiList::add(const String &ssid, const String &password) {
  if (!wifiUsable(ssid.c_str(), password.c_str())) return false;
  int8_t at = find(ssid);
  uint8_t end = at >= 0 ? (uint8_t)at : (count_ < WIFI_SAVED_MAX ? count_ : (uint8_t)(WIFI_SAVED_MAX - 1));
  for (uint8_t i = end; i > 0; i--) networks_[i] = networks_[i - 1];
  networks_[0].ssid = ssid;
  networks_[0].password = password;
  if (at < 0 && count_ < WIFI_SAVED_MAX) count_++;
  return true;
}

bool WifiList::remove(const String &ssid) {
  int8_t at = find(ssid);
  if (at < 0) return false;
  for (uint8_t i = (uint8_t)at; i + 1 < count_; i++) networks_[i] = networks_[i + 1];
  count_--;
  networks_[count_].ssid = "";
  networks_[count_].password = "";
  return true;
}

bool WifiList::promote(const String &ssid) {
  int8_t at = find(ssid);
  if (at <= 0) return false;
  WifiNetwork network = networks_[at];
  for (uint8_t i = (uint8_t)at; i > 0; i--) networks_[i] = networks_[i - 1];
  networks_[0] = network;
  return true;
}

void WifiList::clear() {
  for (uint8_t i = 0; i < count_; i++) {
    networks_[i].ssid = "";
    networks_[i].password = "";
  }
  count_ = 0;
}

int8_t WifiList::find(const String &ssid) const {
  for (uint8_t i = 0; i < count_; i++) {
    if (networks_[i].ssid == ssid) return (int8_t)i;
  }
  return -1;
}

int8_t WifiCandidates::find(const String &ssid) const {
  for (uint8_t i = 0; i < count; i++) {
    if (at[i]->ssid == ssid) return (int8_t)i;
  }
  return -1;
}

void wifiCandidates(const WifiList &saved, const WifiNetwork *sketch, uint8_t sketchCount, WifiCandidates &out) {
  out.count = 0;
  for (uint8_t i = 0; i < saved.count(); i++) {
    out.at[out.count] = &saved[i];
    out.saved[out.count] = true;
    out.count++;
  }
  if (saved.aside) return;
  for (uint8_t i = 0; i < sketchCount && out.count < WIFI_CANDIDATES_MAX; i++) {
    if (sketch[i].ssid.length() == 0 || out.find(sketch[i].ssid) >= 0) continue;
    out.at[out.count] = &sketch[i];
    out.saved[out.count] = false;
    out.count++;
  }
}

uint8_t wifiOrder(const WifiCandidates &list, ScanSource *scan, int8_t last, uint8_t *order) {
  int best[WIFI_CANDIDATES_MAX];
  bool seen[WIFI_CANDIDATES_MAX];
  for (uint8_t i = 0; i < list.count; i++) {
    seen[i] = false;
    best[i] = 0;
  }
  uint8_t inReach = 0;
  int found = scan != nullptr ? scan->count() : 0;
  for (int k = 0; k < found; k++) {
    int8_t i = list.find(scan->ssid(k));  // a hidden network (no name) is none of them
    if (i < 0) continue;
    int rssi = scan->rssi(k);
    if (!seen[i]) inReach++;
    if (!seen[i] || rssi > best[i]) best[i] = rssi;  // the strongest of its access points
    seen[i] = true;
  }
  uint8_t n = 0;
  // In reach: the saved ones, then the sketch's, each strongest first (equal signals keep the list's order).
  for (uint8_t pass = 0; pass < 2; pass++) {
    uint8_t from = n;
    for (uint8_t i = 0; i < list.count; i++) {
      if (!seen[i] || (int8_t)i == last || list.saved[i] != (pass == 0)) continue;
      uint8_t at = n;
      while (at > from && best[order[at - 1]] < best[i]) {
        order[at] = order[at - 1];
        at--;
      }
      order[at] = i;
      n++;
    }
  }
  for (uint8_t i = 0; i < list.count; i++) {
    if (!seen[i] && (int8_t)i != last) order[n++] = i;
  }
  if (last >= 0 && last < (int8_t)list.count) order[n++] = (uint8_t)last;
  return inReach;
}

void WifiChooser::endScan() {
  if (scan_ == nullptr) return;
  scan_->clear();  // what a scan still running finds is dropped
  scan_ = nullptr;
}

void WifiChooser::restart() {
  endScan();
  phase_ = Phase::Start;
  last_ = -1;
  rounds_ = 0;  // the network that worked last first again
}

void WifiChooser::upOn(int8_t index) {
  endScan();
  current_ = index;
  phase_ = Phase::Up;
}

void WifiChooser::giveUp() {
  endScan();
  last_ = current_;
  phase_ = Phase::Start;
}

bool WifiChooser::takeJoined() {
  bool joined = joined_;
  joined_ = false;
  return joined;
}

void WifiChooser::turn(WifiRadio &radio, const WifiCandidates &list, uint8_t index, unsigned long now) {
  turn_ = index;
  current_ = (int8_t)order_[index];
  radio.join(*list.at[current_]);
  phase_ = Phase::Trying;
  at_ = now;
}

void WifiChooser::beginRound(WifiRadio &radio, const WifiCandidates &list, unsigned long now) {
  rounds_++;
  ScanDriver *scan = radio.scanner();
  if (rounds_ > 1 && scan != nullptr) {
    radio.idle();  // a scan beside a station that joins drops it (ESP8266), or is refused (ESP32)
    if (scan->start()) {
      scan_ = scan;
      phase_ = Phase::Scanning;
      at_ = now;
      return;
    }
  }
  wifiOrder(list, nullptr, last_, order_);
  // The first round: the network that worked last, then the scans; with no scans, all in turn.
  orderCount_ = rounds_ == 1 && scan != nullptr ? 1 : list.count;
  turn(radio, list, 0, now);
}

bool WifiChooser::step(WifiRadio &radio, const WifiCandidates &list, unsigned long now) {
  if (list.count == 0) return false;
  switch (phase_) {
    case Phase::Start:
      beginRound(radio, list, now);
      return false;
    case Phase::Scanning: {
      int found = scan_->complete();
      if (found == -1 && now - at_ < SCAN_MS) return false;
      // One that failed, or ran past SCAN_MS, orders by the list.
      uint8_t inReach = wifiOrder(list, found >= 0 ? &scan_->found() : nullptr, last_, order_);
      endScan();
      orderCount_ = list.count;
      radio.scanned(inReach, list.count);
      turn(radio, list, 0, now);
      return false;
    }
    case Phase::Trying: {
      if (current_ < 0 || current_ >= (int8_t)list.count) {
        phase_ = Phase::Start;  // the list changed under the round
        return false;
      }
      if (radio.up(now)) {
        phase_ = Phase::Up;
        joined_ = true;
        return true;
      }
      bool settled = false;
      JoinProblem problem = radio.problem(settled);
      bool final = settled && problem != JoinProblem::None && now - at_ >= MIN_TURN_MS;
      if (!final && now - at_ < TURN_MS) return false;
      if (turn_ + 1 < orderCount_) {
        turn(radio, list, turn_ + 1, now);
      } else {
        phase_ = Phase::Start;
      }
      return false;
    }
    case Phase::Up:
      if (radio.up(now)) return true;
      phase_ = Phase::Dropped;  // the driver heals a short drop by itself
      at_ = now;
      return false;
    case Phase::Dropped:
      if (radio.up(now)) {
        phase_ = Phase::Up;
        return true;
      }
      if (now - at_ >= DROP_MS) phase_ = Phase::Start;
      return false;
  }
  return false;
}

}  // namespace iotaps
#endif
