// The ports between the IoTAPS core and a board: the network, the board itself (storage,
// updates, restart, memory), and the MQTT session. The core never includes a board header;
// each adapter implements these for one board or network.
#pragma once
#include <math.h>

#include <Arduino.h>
#include <Client.h>
#include <ArduinoJson.h>

namespace iotaps {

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

// Wi-Fi setup without code: the board's own hotspot with a small page. poll() runs in
// short steps (it never waits for a phone) and returns true when the page was sent a network;
// answer() then tells the phone whether it was taken.
class SetupPortal {
 public:
  virtual ~SetupPortal() {}
  virtual bool begin(const char *hotspot) = 0;
  virtual bool poll(String &ssid, String &password, String &code) = 0;
  virtual void answer(bool ok, const char *message) = 0;
  virtual void end() = 0;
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
  // A bootloader that tries a new image once and goes back to the old one unless the image is
  // confirmed (MCUboot on mbed boards): trialBoot() says this is such a try, and
  // confirm() keeps it. The library confirms once the board reached IoTAPS, and restarts (back
  // to the old image) when a try has not reached IoTAPS for TRIAL_MS.
  static const unsigned long TRIAL_MS = 600000UL;
  virtual bool trialBoot() { return false; }
  virtual void confirm() {}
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
  // The USB serial port of setup protocol 1, prepared for its long lines; nullptr: none.
  virtual Stream *console() { return nullptr; }
  virtual Store *store() { return nullptr; }
  virtual Updater *updater() { return nullptr; }
  // The hotspot for Wi-Fi setup; nullptr: this board has none.
  virtual SetupPortal *setupPortal() { return nullptr; }
  // The same over Bluetooth LE; nullptr: none. Both may run at once.
  virtual SetupPortal *bleSetupPortal() { return nullptr; }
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
  // A line about the connection for the log ("IP 192.168.1.20, RSSI -61 dBm").
  virtual String describe() { return String(); }
  // The TLS client to the broker. trust() loads the root certificate(s) once; false when the
  // network cannot verify with them (the core then refuses to connect).
  virtual bool trust(const char *rootCaPem) = 0;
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
