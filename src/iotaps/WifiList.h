// Several Wi-Fi networks (1.0.2): a board moves between networks without setup.
//
// The board may join the networks Wi-Fi setup saved (the hotspot page, Bluetooth, USB: at most
// WIFI_SAVED_MAX, the one it last reached IoTAPS over first) and the sketch's own (begin()'s and
// IoTAPS.addWifi()'s, unless the setup button or forget-wifi set them aside). With one network the
// board joins it as before. With several, WifiChooser joins one a step at a time: after a restart
// the one that worked last; after that, or after a drop the driver did not heal, a scan first, then
// those in reach, saved before the sketch's and strongest first, then the rest (a hidden network
// is in no scan). A network over which IoTAPS stays out of reach is tried after the others.
// Apart from the radio, so the host tests run it: Core gives it the board's network.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include "NetworkScan.h"
#include "Ports.h"

namespace iotaps {

const uint8_t WIFI_SAVED_MAX = 5;   // networks Wi-Fi setup keeps
const uint8_t WIFI_SKETCH_MAX = 5;  // the sketch's: begin()'s and addWifi()'s
const uint8_t WIFI_CANDIDATES_MAX = WIFI_SAVED_MAX + WIFI_SKETCH_MAX;
const size_t WIFI_SSID_MAX = 32, WIFI_PASSWORD_MAX = 64;  // bytes

struct WifiNetwork {
  String ssid, password;
};

// Whether a network can be kept: a name of 1 to 32 bytes and a password of at most 64.
bool wifiUsable(const char *ssid, const char *password);

// The networks Wi-Fi setup saved, the one the board last reached IoTAPS over first.
class WifiList {
 public:
  // The saved record (Store::saveWifi), parsed by the caller (one JSON reader and writer in the
  // image: Core's). 1.0.1 wrote {"ssid","password","over"}, or {"ssid":"","forgotten":true,"over"}
  // once the sketch's Wi-Fi was set aside. 1.0.2 adds "networks" (the list) and "aside", and keeps
  // the first network in 1.0.1's fields, so the firmware of 1.0.1 still joins it after an update
  // rolled back. False: not a record.
  bool read(JsonVariantConst record);
  // False when there is nothing to keep (no network, nothing set aside): the record goes.
  bool write(JsonDocument &record) const;
  // To the front; one of the same name gives way, and past WIFI_SAVED_MAX the last one goes.
  // False: not a usable network.
  bool add(const String &ssid, const String &password);
  bool remove(const String &ssid);
  // To the front: the board reached IoTAPS over it. True when the order changed.
  bool promote(const String &ssid);
  void clear();
  int8_t find(const String &ssid) const;  // -1: not saved
  uint8_t count() const { return count_; }
  const WifiNetwork &operator[](uint8_t i) const { return networks_[i]; }
  // The setup button or forget-wifi set the sketch's networks aside, until its Wi-Fi changes.
  bool aside = false;
  // The fingerprint of the sketch's networks the record was made over ("" a sketch without Wi-Fi):
  // a sketch flashed with other Wi-Fi starts over (Core).
  String over;

 private:
  WifiNetwork networks_[WIFI_SAVED_MAX];
  uint8_t count_ = 0;
};

// The networks the board may join, saved first (most recent first), then the sketch's in their
// order unless `saved.aside`, each name once: a saved one wins over the sketch's of the same name.
// It points into `saved` and `sketch`: made again whenever either changes.
struct WifiCandidates {
  const WifiNetwork *at[WIFI_CANDIDATES_MAX];
  bool saved[WIFI_CANDIDATES_MAX];
  uint8_t count = 0;
  int8_t find(const String &ssid) const;
};
void wifiCandidates(const WifiList &saved, const WifiNetwork *sketch, uint8_t sketchCount, WifiCandidates &out);

// A round's order, as indexes into `list`: those the scan found, saved before the sketch's and
// strongest first, then those it did not find, in the list's order (none found, or no scan: the
// list's order). `last` (-1 none) goes after all the others. Returns how many were in reach.
uint8_t wifiOrder(const WifiCandidates &list, ScanSource *scan, int8_t last, uint8_t *order);

// The board's network, as WifiChooser drives it (Core gives the real one).
class WifiRadio {
 public:
  virtual ~WifiRadio() {}
  virtual void join(const WifiNetwork &network) = 0;  // configure() and begin(): joined from the next step
  virtual bool up(unsigned long now) = 0;             // the network's step()
  virtual JoinProblem problem(bool &settled) = 0;     // the network's joinProblem()
  virtual void idle() = 0;                            // the station stopped, before a scan
  virtual ScanDriver *scanner() = 0;                  // nullptr: no scan now (or ever)
  virtual void scanned(uint8_t inReach, uint8_t count) { (void)inReach, (void)count; }
};

// Joining one of several networks, a step at a time. Each network gets its turn until it is up, its
// driver's word on it is final (a wrong password, not found), or TURN_MS. After the first round the
// rounds start with a scan (at most SCAN_MS; one that fails orders by the list). Once up, a drop
// is the driver's to heal for DROP_MS, then a round starts.
class WifiChooser {
 public:
  static const unsigned long TURN_MS = 20000;
  static const unsigned long MIN_TURN_MS = 2000;  // a driver's word counts from then on
  static const unsigned long SCAN_MS = 10000;
  static const unsigned long DROP_MS = 20000;
  // A new round at the next step, from the start of the list (the list changed, or the board
  // goes back to its networks after a setup try).
  void restart();
  // The network at `index` is up now (setup joined it before keeping it).
  void upOn(int8_t index);
  // No IoTAPS over the network that is up: a round with it last.
  void giveUp();
  // True while a network is up.
  bool step(WifiRadio &radio, const WifiCandidates &list, unsigned long now);
  int8_t current() const { return current_; }  // on its turn, or up; -1 none
  bool isUp() const { return phase_ == Phase::Up; }
  uint32_t rounds() const { return rounds_; }
  // True once after each join by a turn: the core notes the network in use.
  bool takeJoined();

 private:
  enum class Phase : uint8_t { Start, Scanning, Trying, Up, Dropped };
  void beginRound(WifiRadio &radio, const WifiCandidates &list, unsigned long now);
  void endScan();
  void turn(WifiRadio &radio, const WifiCandidates &list, uint8_t index, unsigned long now);
  Phase phase_ = Phase::Start;
  uint8_t order_[WIFI_CANDIDATES_MAX] = {};
  uint8_t orderCount_ = 0, turn_ = 0;
  int8_t current_ = -1, last_ = -1;
  bool joined_ = false;
  uint32_t rounds_ = 0;
  unsigned long at_ = 0;
  ScanDriver *scan_ = nullptr;  // the round's scan
};

}  // namespace iotaps
