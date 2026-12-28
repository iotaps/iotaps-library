// The ports between the IoTAPS core and a board: the network, the board itself (storage,
// updates, restart, memory), and the MQTT session. The core never includes a board header;
// each adapter implements these for one board or network.
#pragma once
#include <math.h>

#include <Arduino.h>
#include <Client.h>
#include <ArduinoJson.h>

#include "ResetRecord.h"

namespace iotaps {

class ScanDriver;  // NetworkScan.h
class BleAead;     // BleSession.h

// Where the connection and an update's outcome are kept across restarts (NVS namespace "iotaps"
// on ESP32; /iotaps-connection.json and /iotaps-ota.json on LittleFS/Linux).
// Readings kept while offline (OfflineLog.h): a ring of text segments, each read
// and written whole, and a small meta record. Segments are files on LittleFS, keys in NVS.
class LogFiles {
 public:
  virtual ~LogFiles() {}
  virtual uint8_t segments() const = 0;
  virtual size_t capacity() const = 0;  // the most bytes the platform lets the ring use
  virtual bool load(uint8_t segment, String &text) = 0;  // "" and true when the segment is empty
  virtual bool save(uint8_t segment, const String &text) = 0;  // "" erases it
  virtual bool loadMeta(String &json) = 0;
  virtual bool saveMeta(const String &json) = 0;
};

// What the board answers to a network sent from the setup page or over Bluetooth (1.0.2).
// Ready: nothing sent yet. Checking: received (Bluetooth says so itself). Connecting: the setup
// code is right and the board is joining the network, setup still open. Then one of the others
// ends the request: Saved (the board joined it and keeps it), Invalid (no network name, or too
// long), WrongCode, Locked (too many wrong codes: none is checked for a while), WrongPassword and
// NotFound (the network said so; nothing saved), Timeout (not joined in time; nothing saved).
// Online comes after Saved on the hotspot's page: the board reached IoTAPS.
enum class SetupState : uint8_t { Ready, Checking, Connecting, Saved, Invalid, WrongCode, Locked, WrongPassword, NotFound, Timeout, Online };
// The state's name on the setup page and over Bluetooth: "connecting", "wrong_password"...
inline const char *setupStateName(SetupState state) {
  switch (state) {
    case SetupState::Ready: return "ready";
    case SetupState::Checking: return "checking";
    case SetupState::Connecting: return "connecting";
    case SetupState::Saved: return "saved";
    case SetupState::Invalid: return "invalid";
    case SetupState::WrongCode: return "wrong_code";
    case SetupState::Locked: return "locked";
    case SetupState::WrongPassword: return "wrong_password";
    case SetupState::NotFound: return "not_found";
    case SetupState::Timeout: return "timeout";
    case SetupState::Online: return "online";
  }
  return "invalid";
}
// What 1.0.1 said for it ("ready", "checking", "saved" or "refused"): consoles from before 1.0.2
// read only that, so every new refusal reads as a refusal there and Connecting as still checking.
inline const char *setupStateBefore102(SetupState state) {
  if (state == SetupState::Ready) return "ready";
  if (state == SetupState::Saved || state == SetupState::Online) return "saved";
  if (state == SetupState::Checking || state == SetupState::Connecting) return "checking";
  return "refused";
}
// An answer with what the setup page shows beside its text (1.0.2): the network it is about
// ("" none), the seconds a lock has left (Locked), the address the board got (Saved, "" none).
struct SetupAnswer {
  SetupState state;
  const char *message;
  const char *ssid;
  unsigned long waitS;
  const char *ip;
};

// What the setup page and Bluetooth say about the board (1.0.2): the name it opens under
// ("IoTAPS-dev_7k2m9qx4hp"), the device ID, its name ("" none), chip, firmware and library
// version; and the hotspot's WPA2 password (SetupCode.h, the Connect tab shows it; "" an open
// hotspot), never shown on the page.
struct SetupInfo {
  const char *hotspot;
  const char *device;
  const char *name;
  const char *chip;
  const char *firmware;
  const char *sdk;
  const char *password;
  const char *saved;  // the network the board keeps ("" none), marked in the list of networks nearby
  bool identify;      // the board has a status LED, which identifyBoard() flashes
  // The setup key (SetupCode.h, 32 bytes) of the secret IoTAPS shows the setup code for, and during
  // a rotation of the next one (nullptr none): what the sealed Bluetooth session is keyed with.
  const uint8_t *setupKey;
  const uint8_t *nextSetupKey;
};
// Identify (1.0.2, Bluetooth setup): the status LED flashes white for `ms` so a person sees which
// board this is, and Serial says so; false without a status LED.
bool identifyBoard(unsigned long ms);

// Wi-Fi setup without code: the board's own hotspot with a small page. poll() runs in
// short steps (it never waits for a phone) and returns true when the page was sent a network;
// answer() then tells the phone what became of it: Connecting while the board tries the network,
// then one of the final states (1.0.2; before, the network was saved untried).
class SetupPortal {
 public:
  virtual ~SetupPortal() {}
  virtual bool begin(const SetupInfo &info) = 0;
  virtual bool poll(String &ssid, String &password, String &code) = 0;
  virtual void answer(const SetupAnswer &answer) = 0;
  // Between steps while the board is busy with a network (on trial, 1.0.2): pages and status keep
  // going out; a network sent meanwhile waits for the next poll().
  virtual void serve() {}
  virtual void end() = 0;
  // Whether the station runs while this is open, so a network is tried before it is kept
  // (1.0.2): Bluetooth and the hotspot beside the station (AP+STA); not a hotspot that has the
  // radio to itself (an older Pico core), whose network is saved untried.
  virtual bool keepsStation() { return true; }
  // Whether the board may keep trying its own Wi-Fi while this is open (1.0.2): Bluetooth leaves
  // the radio to the Wi-Fi; the hotspot runs beside the station (AP+STA) while no phone is on it.
  virtual bool stationRetries() { return keepsStation(); }
};
// The hotspot page is linked in only by sketches that include <IoTAPSWifiSetup.h>, which defines
// this; the library's weak default answers none, so other sketches carry no access point code.
SetupPortal *wifiSetupPortal();
// Wi-Fi setup over Bluetooth LE (ESP32): defined by <IoTAPSBleSetup.h>, the same way.
SetupPortal *bleSetupPortal();
class Store {
 public:
  virtual ~Store() {}
  virtual bool begin() = 0;
  virtual bool loadConnection(String &json) = 0;
  virtual bool saveConnection(const String &json) = 0;
  virtual void forgetConnection() = 0;
  // Reads the outcome of the last update and forgets it; false when there is none.
  virtual bool takeOtaOutcome(String &id, String &status) = 0;
  virtual void saveOtaOutcome(const String &id, const String &status) = 0;
  // The last command value of each key, restored through the handlers at boot so the
  // outputs come back without the network. Default: not kept.
  virtual bool loadCommands(String &json) {
    (void)json;
    return false;
  }
  virtual bool saveCommands(const String &json) {
    (void)json;
    return false;
  }
  // Counters kept across restarts, such as the boot count. Default: not kept.
  virtual bool loadStats(String &json) {
    (void)json;
    return false;
  }
  virtual bool saveStats(const String &json) {
    (void)json;
    return false;
  }
  // Where readings taken offline are kept; nullptr: this board keeps none.
  virtual LogFiles *logFiles() { return nullptr; }
  // A secret rotation in progress or done: the next secret, or the one that replaced
  // the compiled one. Default: not kept, and the board does not rotate.
  virtual bool loadRotation(String &json) {
    (void)json;
    return false;
  }
  virtual bool saveRotation(const String &json) {
    (void)json;
    return false;
  }
  // A trust bundle from IoTAPS (1.0.2): {"version","expires","pem"}. Default: not kept, and the
  // board takes no trust updates.
  virtual bool keepsTrust() const { return false; }
  virtual bool loadTrust(String &json) {
    (void)json;
    return false;
  }
  virtual bool saveTrust(const String &json) {
    (void)json;
    return false;
  }
  // The Wi-Fi set up without code: {"ssid": ..., "password": ...}; "" forgets it.
  virtual bool loadWifi(String &json) {
    (void)json;
    return false;
  }
  virtual bool saveWifi(const String &json) {
    (void)json;
    return false;
  }
};

// Writes a new firmware image. The core streams the image and checks its SHA-256 itself; it
// holds the last bytes back until the hash matched, so end() only ever completes a verified
// image and abort() always finds an unfinished one.
class Updater {
 public:
  virtual ~Updater() {}
  virtual size_t space() = 0;  // the largest image that fits
  virtual bool begin(size_t size, String &why) = 0;
  virtual bool write(const uint8_t *data, size_t length, String &why) = 0;
  virtual bool end(String &why) = 0;  // the image is complete and verified: boot it next
  virtual void abort() = 0;
  // A bootloader that tries a new image and goes back to the old one unless the image is
  // confirmed (MCUboot on mbed boards; the ESP32's app rollback, 1.0.2): trialBoot() says this
  // start is such a try, and confirm() keeps the image. A reset before that goes back. The library
  // confirms once the board reached IoTAPS, and goes back when a try has not reached IoTAPS after
  // TRIAL_MS with the network up (1.0.2: an outage is not the firmware's fault), or TRIAL_MAX_MS in
  // all (a firmware that breaks the network).
  static const unsigned long TRIAL_MS = 600000UL;
  static const unsigned long TRIAL_MAX_MS = 3600000UL;
  virtual bool trialBoot() { return false; }
  virtual void confirm() {}
  // Back to the previous image now, also after confirm() (1.0.2: an update that crash-loops): marks
  // this one bad and restarts. False when there is no previous image, or the board cannot.
  virtual bool rollBack() { return false; }
  // The image written last was given up before it ran IoTAPS (the bootloader went back to this
  // one); false where the board cannot tell.
  virtual bool rolledBack() { return false; }
  // Which image is running (the ESP32: the start of its ELF SHA-256), so a rollback only ever
  // undoes the image IoTAPS installed; empty where the board cannot tell.
  virtual String imageId() { return String(); }
};
// Updates over the air on boards whose updater is opt-in: <IoTAPSMcuboot.h> (Portenta H7,
// GIGA R1, Opta), <IoTAPSUnoR4Ota.h>, <IoTAPSSamdOta.h> (MKR WiFi 1010, Nano 33 IoT) and
// <IoTAPSNanoRp2040Ota.h> define this; the library's weak default answers none.
Updater *boardUpdater();

// The board: chip, memory, randomness, restart, the serial console, storage and updates.
class Platform {
 public:
  virtual ~Platform() {}
  virtual const char *chip() = 0;  // "esp32", "esp8266", "rp2040", "samd21", "linux"...
  virtual String resetReason() { return "Unknown"; }
  virtual long freeHeap() { return -1; }       // -1: unknown (not reported)
  virtual long largestBlock() { return -1; }
  // Below these for 10 minutes the board is about to fail: IoTAPSConfig::lowMemoryRestart (1.0.2).
  // -1: no floor.
  virtual long heapFloor() { return -1; }
  virtual long blockFloor() { return -1; }
  // System telemetry. A negative value or NAN: the board cannot tell, and the value is
  // left out of the envelope.
  virtual long cpuMhz() { return -1; }
  virtual float cpuLoadPct() { return NAN; }  // an estimate where a board gives one (ESP32)
  virtual float chipTempC() { return NAN; }
  virtual long minFreeHeap() { return -1; }   // the lowest free memory since boot
  virtual long flashSize() { return -1; }     // bytes of flash
  virtual long psramSize() { return -1; }     // bytes of PSRAM; 0 when the board has none
  virtual uint32_t random32() = 0;
  virtual void restart() = 0;
  // The library's breadcrumb (ResetRecord.h, 1.0.2): a few bytes in memory a reset does not clear
  // (a power cut does). The core reads them in begin() and writes them while it runs; a board
  // that keeps none says false and the library reports only resetReason().
  virtual bool keepsResetRecord() { return false; }
  virtual void loadResetRecord(ResetRecord &record) { (void)record; }
  virtual void saveResetRecord(const ResetRecord &record) { (void)record; }
  // The hardware watchdog (1.0.2): watchTask() puts the calling task (or the only loop) under it,
  // restarting the board when feedWatchdog() has not come from it for `seconds`; false: this
  // board cannot. Called once, from the task to watch.
  virtual bool watchTask(unsigned long seconds) {
    (void)seconds;
    return false;
  }
  virtual void feedWatchdog() {}
  // The USB serial port of setup protocol 1, prepared for its long lines; nullptr: none.
  virtual Stream *console() { return nullptr; }
  virtual Store *store() { return nullptr; }
  virtual Updater *updater() { return nullptr; }
  // The hotspot for Wi-Fi setup; nullptr: this board has none.
  virtual SetupPortal *setupPortal() { return nullptr; }
  // The same over Bluetooth LE; nullptr: none. Both may run at once.
  virtual SetupPortal *bleSetupPortal() { return nullptr; }
  // AES-128-GCM (BleSession.h's interface), for the sealed password of a Wi-Fi change from IoTAPS
  // (1.0.2, WifiChange.h); nullptr: this board takes none (fw_features then lacks wifi-remote).
  virtual BleAead *aead() { return nullptr; }
  // Between two network steps (lets a watchdog or the RTOS run).
  virtual void idle() {}
  // Runs `body(arg)` in a task of its own, beside loop(), so the network never holds up the
  // sketch. False when the board has no tasks (the network then runs inside IoTAPS.run()).
  virtual bool startTask(void (*body)(void *), void *arg) {
    (void)body, (void)arg;
    return false;
  }
  // Guards the few things the sketch and the network task share (recursive; nothing while
  // there is no task).
  virtual void lock() {}
  virtual void unlock() {}
};

// What a failed attempt to join a Wi-Fi network said (Network::joinProblem, 1.0.2).
enum class JoinProblem : uint8_t { None, WrongPassword, NotFound };

// How the board reaches the internet. Every method returns at once.
class Network {
 public:
  virtual ~Network() {}
  virtual const char *kind() const = 0;  // "wifi", "ethernet", "cellular", "linux"
  // Wi-Fi needs a network name in the connection; the others do not.
  virtual bool needsSsid() const { return false; }
  // The network name and password (Wi-Fi), from the sketch or the saved connection.
  virtual void configure(const char *ssid, const char *password) { (void)ssid, (void)password; }
  // Called once from IoTAPS.begin().
  virtual void begin() = 0;
  // One step towards an IP connection; true when it is up.
  virtual bool step(unsigned long now) = 0;
  // Drops the connection; the next steps start it again.
  virtual void reset() = 0;
  // Whether the link is still up, asked a few times a second while the board is connected to
  // IoTAPS: down for a few seconds closes the MQTT session at once, so the board reconnects as
  // soon as the link is back instead of after the link watchdog (1.0.2). Default: up (the
  // session's own errors and the watchdog notice a lost link).
  virtual bool linkUp() { return true; }
  // Why the link last went down, for the log and the wifi_disconnect_reason attribute
  // ("no_ap_found (201)"); empty: not known.
  virtual String downReason() { return String(); }
  // What the driver said about joining the network given to begin() (1.0.2: Wi-Fi setup tries a
  // network before it keeps it): the last failed attempt's word, and `settled` once that is final
  // (attempts in a row said it, or the driver stopped trying). None: no attempt has failed yet,
  // or the board cannot tell (setup then waits for its time limit).
  virtual JoinProblem joinProblem(bool &settled) {
    settled = false;
    return JoinProblem::None;
  }
  // The radio's scans, for joining one of several Wi-Fi networks (1.0.2, WifiList.h): the Wi-Fi of
  // the ESP32, the ESP8266 and the Pico W (arduino-pico 6). nullptr: none, the networks are tried
  // in their order.
  virtual ScanDriver *scanner() { return nullptr; }
  // A line about the connection for the log ("IP 192.168.1.20, RSSI -61 dBm").
  virtual String describe() { return String(); }
  // The most the radio may send with, in dBm, from the next join on (1.0.2: brownout restarts
  // in a row lower it, as the radio's peaks are what a weak supply cannot carry). False: this
  // network cannot.
  virtual bool limitTxPower(float dBm) {
    (void)dBm;
    return false;
  }
  // The TLS client to the broker. trust() loads the root certificate(s) once; false when the
  // network cannot verify with them (the core then refuses to connect).
  virtual bool trust(const char *rootCaPem) = 0;
  // IoTAPSConfig::tlsTrust, given before trust() (1.0.2). Only the ESP32 has a choice.
  virtual void trustMode(uint8_t mode) { (void)mode; }
  // What trust() made of the roots, for the tls_trust attribute (Trust.h: "le-yr", "isrg-x1x2",
  // "custom"); nullptr: the roots as given (the core names them itself).
  virtual const char *trustKind() { return nullptr; }
  // Whether trust() may be called again with a trust bundle from IoTAPS, used as given (1.0.2,
  // trustMode(IOTAPS_TRUST_BUNDLE)). Only the ESP32's TLS: its default trust ends in 2028.
  virtual bool trustUpdates() { return false; }
  virtual Client &secure() = 0;
  // A TLS client for an update download from host:port, with the same trust; the broker's
  // client has been stopped before. Default: the broker's client.
  virtual Client &secureFor(const char *host, uint16_t port) { (void)host, (void)port; return secure(); }
  virtual void setTimeouts(unsigned long tcpMs, uint16_t tlsSeconds) { (void)tcpMs, (void)tlsSeconds; }
  // Why the last TLS connection failed (0: no TLS error, -1: the server did not answer).
  virtual int tlsError(char *text, size_t size) { (void)text, (void)size; return 0; }
  // A plain TCP client for the HTTP clock; nullptr when the network has none.
  virtual Client *plain() { return nullptr; }
  // Starts setting the clock (NTP, the modem's network time...). time(nullptr) shows the result,
  // or syncedTime() for networks that hand the time over instead.
  virtual void startClock() {}
  virtual time_t syncedTime() { return 0; }
  // The network's own metrics for every envelope.
  virtual void addMetrics(JsonObject values) { (void)values; }
  // The board's address on this network; empty: unknown.
  virtual String ip() { return String(); }
  virtual String mac() { return String(); }
  // Link details for the attributes: a Wi-Fi channel. With `identifying` also the network's name
  // and its access point (wifi_ssid, wifi_bssid), which can locate the board.
  virtual void addDetails(JsonObject attributes, bool identifying) { (void)attributes, (void)identifying; }
  // Several networks (MultiNetwork). The core says each step whether it is connected to
  // IoTAPS (or holding the link on purpose), lets the network work while connected, and starts
  // over on the new network when switches() changes; switchReason() says why for the log.
  virtual void linkState(bool linked, unsigned long now) { (void)linked, (void)now; }
  virtual void poll(unsigned long now) { (void)now; }
  virtual unsigned long switches() const { return 0; }
  virtual const char *switchReason() const { return ""; }
};

// One MQTT 3.1.1 connection to the broker (QoS 0 and 1), over a network client.
class MqttSession {
 public:
  enum Failure : uint8_t { None, Refused, NetworkFailed, Timeout, Other };
  typedef void (*MessageHandler)(const char *topic, const char *payload, size_t length);
  virtual ~MqttSession() {}
  virtual void begin(const char *host, uint16_t port, Client &client) = 0;
  virtual void setOptions(uint16_t keepAliveSeconds, unsigned long replyTimeoutMs) = 0;
  virtual void setWill(const char *topic, const char *payload, bool retained, int qos) = 0;
  virtual void onMessage(MessageHandler handler) = 0;
  virtual bool connect(const char *clientId, const char *username, const char *password) = 0;
  virtual bool connected() = 0;
  virtual bool loop() = 0;
  virtual bool publish(const char *topic, const char *payload, size_t length, bool retained, int qos) = 0;
  virtual bool subscribe(const char *topic, int qos) = 0;
  virtual void disconnect() = 0;  // a clean DISCONNECT
  virtual void close() = 0;       // drop the network connection without a word
  virtual size_t bufferSize() const = 0;
  virtual Failure failure() = 0;
  virtual int lastError() = 0;
  virtual int returnCode() = 0;  // the CONNACK code: 4 bad credential, 5 not authorised
  // The link watchdog: when a byte last arrived from the broker and was last sent to it.
  virtual unsigned long lastInboundAt() const = 0;
  virtual unsigned long lastOutboundAt() const = 0;
  // Sends an MQTT PINGREQ now (the broker answers with PINGRESP).
  virtual bool ping() = 0;
};

// Where the library's text goes: the sketch's IOTAPS_PRINT, else Serial.
Print &textOut();
// Called from long waits (an update's download) so the status LED keeps its rhythm where the
// network runs inside IoTAPS.run().
void busyTick();
// The core's clock: time(nullptr) when the board has one, else what the network or the HTTP
// Date fallback handed over (adapters whose TLS checks dates read it).
time_t now();
void resetForTests();
// Holds the connection down: says "offline" for the session, disconnects cleanly and does not
// connect again until released. The gateway holds a device while its board is silent.
void holdConnection(bool hold);

// What a board provides by default (weak in the core: a board adapter replaces them).
Platform &platform();
// The board's own Wi-Fi with this name and password, or nullptr when it has none.
Network *defaultNetwork();
// A session for this board's MQTT buffer size.
MqttSession *newSession(size_t bufferSize);

}  // namespace iotaps
