// IoTAPS Library v1.0.2: connect a board to IoTAPS with datastreams over verified MQTT/TLS.
//
// The shortest sketch: four lines from the device's Connect tab, above the include.
//
//   #define IOTAPS_FIRMWARE      "my-firmware 1.0.0"   // reported as `firmware`
//   #define IOTAPS_TEMPLATE_ID   "tpl_xxxxxxxxxx"      // the device type, reported as `template_id`
//   #define IOTAPS_DEVICE_ID     "dev_xxxxxxxxxx"
//   #define IOTAPS_DEVICE_SECRET "..."
//   #include <IoTAPS.h>
//   void setup() { IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD); }   // IoTAPS.begin() for Ethernet,
//   void loop() { IoTAPS.run(); }                              // cellular and Linux
//
// Also before the include: #define IOTAPS_PRINT Serial1 sends the library's text there (without it
// the text goes to Serial, as before; config.log = false silences it), #define IOTAPS_DEBUG adds
// every MQTT message sent and received. The older forms below keep working unchanged.
//
//   #include <IoTAPS.h>
//
//   IOTAPS_WRITE(V10) {                     // a command from the dashboard on V10
//     digitalWrite(RELAY_PIN, param.asInt());
//     IoTAPS.virtualWrite(V10, param.asInt());  // report it back: the widget settles
//   }
//
//   void setup() {
//     // The device ID and the secret from the device's Connect tab: all a sketch needs.
//     IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, "dev_7k2m9qx4hp", "k3Fq9x...");
//     // IoTAPS.begin(nullptr, nullptr, config);      // Wi-Fi from a phone: <IoTAPSWifiSetup.h>
//     // IoTAPS.begin(network, DEVICE_ID, SECRET);    // Ethernet, GSM/LTE (IoTAPSEthernet.h,
//   }                                                  // IoTAPSCellular.h) or custom IoTAPSConfig
//   void loop() { IoTAPS.run(); }
//
// Boards (see README.md): ESP32 and ESP8266 (Wi-Fi, also Ethernet and GSM/LTE), Raspberry Pi
// Pico W, Arduino boards with WiFiNINA (MKR WiFi 1010, Nano 33 IoT, Nano RP2040 Connect), the
// UNO R4 WiFi, the mbed boards (Portenta H7, GIGA R1, Nicla Vision, Opta), any board with a W5500
// or a modem, Linux and Raspberry Pi. Small AVR boards (Uno, Nano, Mega) have no room for TLS:
// on them this header gives the same API over a serial link to the IoTAPS gateway
// (IoTAPSLink.h). The console's /library page shows what to write for each board.
//
// What the library does for you:
// - Going offline never stops the sketch. loop(), timers, pins and command handlers keep
//   running, values wait for the connection, and the board never restarts for being offline
//   (unless config.offlineRestartMs says so). On boards with an RTOS or threads the network
//   runs in a task of its own; elsewhere every network wait is bounded (README, "Offline").
//   Readings taken offline are kept in flash and sent later at the time they were taken
//   (config.offlineStoreKb), and the last command of each key comes back at boot.
// - The network, the clock and MQTT over TLS (port 8883), the broker certificate always
//   verified. Up to four networks with failover (IoTAPS.addNetwork; README, "Several networks").
// - Presence: "online" on .../status after every connect, "offline" as the last will and
//   before every clean disconnect, "online" again every config.heartbeatSeconds.
// - A link watchdog closes and remakes a connection that died without a word.
// - Values are batched: everything written within "Send every" (the device's Settings in
//   IoTAPS, else config.publishIntervalMs) goes out as one telemetry envelope, with the
//   board's health (memory, signal, chip temperature, reconnects...).
// - Commands (.../commands/+, retained per key) arrive after every reconnection too. Handlers
//   run from IoTAPS.run(), never from inside the MQTT library.
// - IoTAPS.log() lines on the device's Logs tab (config.remoteLogLevel).
// - Setup over USB, Wi-Fi from a phone (hotspot "IoTAPS-<device ID>", <IoTAPSWifiSetup.h>; or
//   Bluetooth LE from the Connect tab on the ESP32 family, <IoTAPSBleSetup.h>), and updates over
//   the air (size, SHA-256 and the platform's Ed25519 signature checked before the image may
//   boot): built in on the ESP boards and the Picos, opt-in with <IoTAPSMcuboot.h> (Portenta H7,
//   GIGA R1, Opta), <IoTAPSUnoR4Ota.h>, <IoTAPSSamdOta.h> (MKR WiFi 1010, Nano 33 IoT) and
//   <IoTAPSNanoRp2040Ota.h> (README, "Updates over the air"). The board reports what it does in
//   fw_features.
// - Secret rotation without flashing: the board takes a new secret from IoTAPS, confirms it,
//   and keeps working; a newly flashed secret always wins.
// Devices from stock are claimed in the console with the code on their label and connect with
// the ID and secret they were flashed with. A board without MQTT may post the same envelope over
// HTTP (README, "HTTP").
#pragma once

#include "IoTAPSPins.h"

#if defined(__AVR__) || defined(IOTAPS_LINK)
// Tier 2: no TLS on this board. The same API over a serial link to the IoTAPS gateway.
#include "IoTAPSLink.h"
#else

#include <Arduino.h>
#include <functional>
#include <initializer_list>
#include <time.h>
#define IOTAPS_VERSION "1.0.2"
#define IOTAPS_UNIVERSAL 1

#include "iotaps/Boards.h"
#include "iotaps/Trust.h"  // IOTAPS_TRUST_* for IoTAPSConfig::tlsTrust
// The #define style (Library v1): both values or neither.
#if defined(IOTAPS_DEVICE_ID) && !defined(IOTAPS_DEVICE_SECRET)
#error "IOTAPS_DEVICE_ID needs IOTAPS_DEVICE_SECRET too: copy both from the device's Connect tab, above #include <IoTAPS.h>"
#endif
#if defined(IOTAPS_DEVICE_SECRET) && !defined(IOTAPS_DEVICE_ID)
#error "IOTAPS_DEVICE_SECRET needs IOTAPS_DEVICE_ID too: copy both from the device's Connect tab, above #include <IoTAPS.h>"
#endif
#if defined(IOTAPS_DEVICE_ID)
#define IOTAPS_SKETCH_HAS_ID 1
#else
#define IOTAPS_SKETCH_HAS_ID 0
#endif
// The longest text value IoTAPS accepts (telemetry envelope v1).
#define IOTAPS_MAX_TEXT 1024
// IoTAPSConfig::configSkipLimit's default: the library chooses (1.0.2).
#define IOTAPS_SKIP_AUTO 255

// What the board is doing (IoTAPS.state(), the status LED, onStateChange).
enum IoTAPSState : uint8_t {
  IOTAPS_STATE_IDLE,               // before begin()
  IOTAPS_STATE_WAITING_FOR_SETUP,  // Wi-Fi setup open, or waiting for the connection over USB
  IOTAPS_STATE_CONNECTING_NETWORK,
  IOTAPS_STATE_CONNECTING_CLOUD,   // the network is up; reaching IoTAPS
  IOTAPS_STATE_RUNNING,            // connected to IoTAPS
  IOTAPS_STATE_UPDATING,           // an update over the air is downloading
  IOTAPS_STATE_ERROR,              // IoTAPS refused the device key, or the certificate cannot be checked
};
namespace iotaps {
class Network;
}

// The device's connection, as the IoTAPS console shows it ("Connect" tab, or the wizard's
// sketch). Leave clientId empty to use the connection the console sends over USB.
struct IoTAPSConfig {
  // -- Device-ID connection: device ID and secret from the device's Connect tab --------------
  // Copy both from the device's Connect tab. The library then logs in with username = client ID
  // = deviceId and uses v1/d/<deviceId>/... ; host, port and the root certificates come from
  // src/iotaps/Defaults.h unless host, port or rootCa below are set. When deviceId is set, the
  // fields clientId, username, password and topic are ignored.
  const char *deviceId = "";
  const char *secret = "";
  const char *deviceName = "";
  const char *host = "";      // empty: IOTAPS_DEFAULT_HOST
  uint16_t port = 0;          // 0: IOTAPS_DEFAULT_PORT (8883)
  // -- Explicit MQTT broker connection (optional custom broker credentials) -----------------
  const char *clientId = "";  // must equal the device id
  const char *username = "";
  const char *password = "";
  const char *topic = "";     // v1/<organization>/<project>/<device>/telemetry
  const char *rootCa = "";    // PEM: the broker certificate's roots; empty: IOTAPS_DEFAULT_ROOT_CA
  // How an ESP32 trusts IoTAPS's Let's Encrypt certificate (1.0.2; other boards use the roots
  // they are given): IOTAPS_TRUST_AUTO, the library's choice (the Let's Encrypt YR intermediates,
  // valid until 2028-09-02); IOTAPS_TRUST_ROOTS, ISRG Root X1 and X2 as given (rootCa, or the
  // console's USB setup), checking the 4096-bit signatures on the board. Reported as tls_trust.
  uint8_t tlsTrust = IOTAPS_TRUST_AUTO;
  // Reported as the `firmware` attribute and to the console.
  const char *firmware = "iotaps-arduino " IOTAPS_VERSION;
  // Reported to the console; empty: the chip ("esp32", "esp32s3", "esp8266", "rp2040"...).
  const char *board = "";
  // Blinks while the board waits for the console; -1: no LED.
  int ledPin = -1;
  bool ledActiveLow = false;
  // The shortest time between two telemetry envelopes.
  unsigned long publishIntervalMs = 1000;
  // Connection steps and problems on Serial (115200 baud).
  bool log = true;
  // The IoTAPS logo and the library's version on Serial when begin() runs (with `log`).
  bool showLogo = true;

  // -- Presence, link resilience, and platform defaults -------------------------------------
  // IoTAPS Cloud may send platform defaults for heartbeatSeconds, keepAliveSeconds,
  // offlineRestartMs, networkStuckMs, reportNetworkIds, failoverMs and failbackMs in the
  // retained .../config topic. They apply where the sketch leaves the value below at its
  // default; any custom value set in the sketch is preserved. A new keepalive applies from
  // the next connection, the rest at once.
  // How often "online" is sent again on .../status (IoTAPS accepts 10 to 3600 s; clamped).
  uint16_t heartbeatSeconds = 120;
  // The MQTT keepalive; the broker publishes the will 1.5 x this after the link went silent.
  // IoTAPS's broker takes at most 300 s: a keepalive it refuses (CONNACK 2) gives way to 45 s.
  uint16_t keepAliveSeconds = 45;
  // How long the library waits for each MQTT reply (CONNACK, SUBACK, PUBACK).
  unsigned long replyTimeoutMs = 8000;
  // Link watchdog: nothing received for this long closes the connection. -1: keepalive x 1.5
  // + 3 x replyTimeoutMs; 0: off.
  long linkTimeoutMs = -1;
  // No connection to IoTAPS for this long restarts the board; 0 (the default): never. Going
  // offline never stops or restarts the sketch unless you ask for it here.
  unsigned long offlineRestartMs = 0;
  // When NTP gets no answer (blocked UDP 123), read the clock from the Date header of a plain
  // HTTP answer of the broker's host.
  bool httpClockFallback = true;
  // Commands that may wait for IoTAPS.run() at once, and keys syncVirtual() can replay.
  uint8_t maxQueuedCommands = 16;
  uint8_t maxRemembered = 32;
  // The longest wait for a TCP connection and for a TLS handshake, where the network's client
  // allows setting them (0: the client's own default, up to 30 s and 120 s on some boards).
  unsigned long tcpTimeoutMs = 5000;
  uint16_t tlsHandshakeSeconds = 15;
  // TLS that cannot get memory for its handshake (mbedTLS -32512, BearSSL -1000) five times in a
  // row since the last connection does not heal by retrying with the same heap: the board
  // restarts cleanly to free it, when iotapsRestartAllowed() agrees (1.0.2). false: only retry.
  bool tlsMemoryRestart = true;
  // Free memory, or the largest free block, below the chip's floor for 10 minutes in a row (a slow
  // leak; ESP32 16 KB / 8 KB, ESP8266 6 KB / 3 KB, Pico W 16 KB free) restarts the board cleanly
  // before it hangs: "offline" first, then planned reason low_memory, when no update or setup is
  // under way and iotapsRestartAllowed() agrees (1.0.2). false: only said on Serial.
  bool lowMemoryRestart = true;
  // Run the network in a task of its own beside loop(), on boards with an RTOS or threads
  // (ESP32, Portenta/GIGA/Nicla/Opta, Linux, Pico W with FreeRTOS): loop() then never waits for
  // the network. IoTAPS.run() still runs the handlers in loop(). See README, "Offline".
  bool backgroundNetwork = true;
  // -- Offline continuity, provisioning, and diagnostics ------------------------------------
  // Keep the last command value of each key in flash and run the handlers with them at boot,
  // before the network is up: a relay comes back to its last state after a power cut without
  // IoTAPS. Written at most once per commandSaveMs, and only when a value changed.
  bool restoreCommands = true;
  unsigned long commandSaveMs = 5000;
  // Boards with a network task: when the network task has not come round for this long (a
  // driver that hangs), the library says so on Serial and the Logs tab and remakes the
  // connection as soon as the task is back; still stuck after as long again, it restarts the
  // board, when iotapsRestartAllowed() agrees (1.0.2). 0 (the default): not watched. An
  // update's download does not count.
  unsigned long networkStuckMs = 0;
  // The hardware watchdog (1.0.2): a network task that has not come round for this long restarts
  // the board (ESP32: the task watchdog, which then resets instead of only warning, for every
  // task it watches; Pico W with FreeRTOS: the chip's watchdog, from arduino-pico 6). The
  // library's own waits are far shorter (TLS 20 s, a reply 8 s). 0: off. Where the network runs
  // inside IoTAPS.run() nothing is watched unless watchLoop is set: a loop() that waits longer
  // with delay() would restart the board. The ESP8266's own watchdogs (about 3 s and 8 s without
  // a yield) stay as they are.
  uint16_t watchdogSeconds = 60;
  // Where the network runs inside IoTAPS.run() (Pico W without FreeRTOS, ESP32 with
  // backgroundNetwork = false): watch loop() too, through IoTAPS.run() and IoTAPS.delay(). Only
  // for sketches that never wait longer than watchdogSeconds between two of them.
  bool watchLoop = false;
  // Several networks (IoTAPS.addNetwork): the board moves to the next one when the one in use has
  // had no IP connection, or has not reached IoTAPS, for failoverMs, and tries the earlier ones
  // again one every failbackMs, going back as soon as one has an IP connection.
  unsigned long failoverMs = 60000;
  unsigned long failbackMs = 300000;
  // System telemetry: also send the board's IP and MAC address and the Wi-Fi network's name and
  // access point (wifi_ssid, wifi_bssid). Off by default: an access point can locate the board.
  bool reportNetworkIds = false;
  // Readings written while the board has no connection to IoTAPS are kept in flash (LittleFS
  // on the ESP8266 and Pico W, NVS on the ESP32) and sent oldest first when it is back, each
  // at the time it was taken. -1 (the default): as much as IoTAPS allows (platform
  // settings, default 64 KB on LittleFS and up to 8 KB on ESP32 NVS), and only once IoTAPS
  // has said it takes such readings; 0: never; else at most this many KB.
  long offlineStoreKb = -1;
  // Remote logs: send IoTAPS.log() lines and the library's own messages at this level and
  // above. -1 (the default): the level IoTAPS gives (the device's Settings, else the
  // platform's, info); 0: never; else an IoTAPSLogLevel.
  int8_t remoteLogLevel = -1;
  // Wi-Fi setup without code: with no Wi-Fi in the sketch the board uses the network saved by
  // an earlier setup, or (#include <IoTAPSWifiSetup.h>) opens the hotspot "IoTAPS-<device ID>"
  // (ESP32, ESP8266, Pico W) with a
  // page at http://192.168.4.1 that asks for the network, its password and the setup code (on
  // Serial and on the device's Connect tab); or take the Wi-Fi over USB from the Connect tab.
  // Wi-Fi recovery (Library v1): whenever the Wi-Fi itself has been down for setupAfterMs (not
  // IoTAPS out of reach: then the board only retries), setup opens again. The board keeps trying
  // its network while setup is open and closes setup when it is back (1.0.2): Bluetooth
  // (<IoTAPSBleSetup.h>) leaves the radio to the Wi-Fi, and the hotspot runs beside the station
  // while no phone is on it (on Pico W with arduino-pico 6 or later; older Pico cores alternate
  // configTimeoutMs of hotspot with setupAfterMs of trying the network). Boards with neither only
  // retry. A network sent from a phone or over USB is kept and used from then on, also over the
  // sketch's own Wi-Fi, until a different Wi-Fi is flashed. Holding setupPin LOW for 5 s forgets
  // the saved network (-1: no pin).
  int8_t setupPin = -1;
  unsigned long setupAfterMs = 300000;
  // How long one setup window stays open before the board goes back to its Wi-Fi
  // (IoTAPS.setConfigTimeout; 0: until a network is sent). A board that has no Wi-Fi at all keeps
  // setup open regardless.
  unsigned long configTimeoutMs = 600000;
  // Setup windows in a row that may close without a new network before the board stops opening
  // setup on its own and only retries its Wi-Fi, until the Wi-Fi is back or the board restarts
  // (IoTAPS.setConfigSkipLimit; 0: no limit). IOTAPS_SKIP_AUTO (the default since 1.0.2): 2 once
  // the board has reached IoTAPS since it started (its Wi-Fi works, it is only away), else no
  // limit.
  uint8_t configSkipLimit = IOTAPS_SKIP_AUTO;
  // Follow the device's "Send every" and "Send board health every" from its Settings tab in
  // IoTAPS (the retained .../config, applied live). false: publishIntervalMs and the 60 s
  // health interval of the sketch stay, and the console says the code fixes them.
  bool cloudInterval = true;
  // -- Library v1: the status LED, the setup button and the serial console ---------------------
  // The status LED shows the state: waiting for setup slow blue, connecting slow green, running
  // a slow wave, updating magenta, error a red heartbeat (one colour: the same rhythms). On by
  // default on the board's LED (src/iotaps/Boards.h: a #define IOTAPS_BOARD_<NAME> preset, the
  // board chosen in the IDE, else LED_BUILTIN); statusLedPin picks another (statusLedKind
  // IOTAPS_LED_HIGH, IOTAPS_LED_LOW, or IOTAPS_LED_RGB for an addressable LED on an ESP32);
  // statusLedRgb three PWM pins of an RGB LED. Off when ledPin is the same LED.
  bool statusLed = true;
  int statusLedPin = IOTAPS_PIN_BOARD;
  uint8_t statusLedKind = IOTAPS_LED_HIGH;
  int statusLedRgb[3] = {-1, -1, -1};
  bool statusLedRgbActiveLow = false;  // a common-anode RGB LED
  uint8_t statusLedBrightness = 64;    // an addressable LED's brightness (0-255)
  // The setup button: held 5 s the status LED warns; released then, the board forgets its Wi-Fi
  // and restarts into setup; held past 10 s nothing happens. On by default on the board's button
  // (Boards.h); -1: none. setupPin, when set, is the same button (kept for older sketches).
  int setupButton = IOTAPS_PIN_BOARD;
  // Commands typed in the serial monitor (help, status, wifi, forget-wifi, restart, version,
  // datastreams, and IoTAPS.console().addCommand ones). The library then reads the serial port
  // (it does already where the USB setup runs: ESP32, ESP8266, Pico W). #define IOTAPS_NO_CONSOLE
  // leaves the console out of the build.
  bool console = true;
};

// The serial console (Library v1): a sketch's own commands, and what they print.
typedef std::function<void(const String &args)> IoTAPSCommandHandler;
class IoTAPSConsole : public Print {
 public:
  static const uint8_t MAX_COMMANDS = 8;
  // A command typed as "<name> [args]"; false when the name is taken or 8 are added already.
  bool addCommand(const char *name, IoTAPSCommandHandler handler, const char *help = "");
  size_t write(uint8_t c) override;
  size_t write(const uint8_t *buffer, size_t size) override;
  using Print::write;
};

class TimeInputParam;
// A command's value, or one comma-separated field of it (param[0], param[1]...).
// A boolean arrives as 1 or 0, a number as its text, a text as itself; isBool() and
// isNumber() tell which the dashboard sent.
class IoTAPSParam {
 public:
  enum Kind : uint8_t { Text, Boolean, Number };
  explicit IoTAPSParam(const String &text, Kind kind = Text) : text_(text), kind_(kind) {}
  Kind kind() const { return kind_; }
  bool isBool() const { return kind_ == Boolean; }
  bool isNumber() const { return kind_ == Number; }
  bool isText() const { return kind_ == Text; }
  const char *asStr() const { return text_.c_str(); }
  const char *asString() const { return text_.c_str(); }
  int asInt() const;
  long asLong() const;
  long long asLongLong() const;
  float asFloat() const { return (float)asDouble(); }
  double asDouble() const;
  bool asBool() const { return asDouble() != 0; }
  bool isEmpty() const { return text_.length() == 0; }
  // Fields of a text such as the joystick's "x,y".
  size_t count() const;
  IoTAPSParam operator[](size_t index) const;
  // The Time input widget's value read as start, stop, days and zone (Library v1).
  TimeInputParam asTimeInput() const;
 private:
  String text_;
  Kind kind_;
};

// The Time input widget's value: "start=08:00;stop=17:00;days=12345;tz=Asia/Kolkata".
// Days are 1 = Monday to 7 = Sunday; without days every day is selected.
class TimeInputParam {
 public:
  explicit TimeInputParam(const IoTAPSParam &param);
  bool isValid() const { return valid_; }
  bool hasStartTime() const { return startMinute_ >= 0; }
  int getStartHour() const { return startMinute_ < 0 ? 0 : startMinute_ / 60; }
  int getStartMinute() const { return startMinute_ < 0 ? 0 : startMinute_ % 60; }
  bool hasStopTime() const { return stopMinute_ >= 0; }
  int getStopHour() const { return stopMinute_ < 0 ? 0 : stopMinute_ / 60; }
  int getStopMinute() const { return stopMinute_ < 0 ? 0 : stopMinute_ % 60; }
  bool isWeekdaySelected(int day) const { return day >= 1 && day <= 7 && (days_ & (1 << day)) != 0; }
  // The IANA zone the times are in (the widget's, or the browser's that sent it).
  const String &getTZ() const { return tz_; }

 private:
  bool valid_ = false;
  int startMinute_ = -1;
  int stopMinute_ = -1;
  uint8_t days_ = 0xFE;  // bits 1..7
  String tz_ = "UTC";
};

// A value for virtualWrite: a boolean, a whole or decimal number, or a text.
class IoTAPSValue {
 public:
  enum Kind : uint8_t { Boolean, Integer, Decimal, Text };
  IoTAPSValue(bool value) : kind_(Boolean), integer_(value ? 1 : 0) {}
  IoTAPSValue(int value) : kind_(Integer), integer_(value) {}
  IoTAPSValue(unsigned int value) : kind_(Integer), integer_(value) {}
  IoTAPSValue(long value) : kind_(Integer), integer_(value) {}
  IoTAPSValue(unsigned long value) : kind_(Integer), integer_(value) {}
  IoTAPSValue(long long value) : kind_(Integer), integer_(value) {}
  IoTAPSValue(unsigned long long value) : kind_(Integer), integer_((long long)value) {}
  IoTAPSValue(float value) : kind_(Decimal), decimal_(value) {}
  IoTAPSValue(double value) : kind_(Decimal), decimal_(value) {}
  IoTAPSValue(const char *value) : kind_(Text), text_(value) {}
  IoTAPSValue(const String &value) : kind_(Text), text_(value) {}
  Kind kind() const { return kind_; }
  long long integer() const { return integer_; }
  double decimal() const { return decimal_; }
  const String &text() const { return text_; }
  // The value as text: 1 or 0, the number as the envelope writes it, or the text itself.
  void appendTo(String &out) const;

 private:
  Kind kind_;
  long long integer_ = 0;
  double decimal_ = 0;
  String text_;
};

typedef std::function<void(const IoTAPSParam &)> IoTAPSWriteHandler;
typedef std::function<void(const String &)> IoTAPSSetupHandler;

// The Terminal widget's datastream: print lines to it (IoTAPS.terminal.println("...")). Lines
// written within a second go out together as one text value; text typed in the widget
// arrives as a command, handled with IOTAPS_WRITE on the same key.
class IoTAPSTerminal : public Print {
 public:
  void attach(IoTAPSVirtualPin pin);
  void attach(const char *key);
  size_t write(uint8_t c) override;
  size_t write(const uint8_t *buffer, size_t size) override;
  using Print::write;
  // Sends a line that has no line break yet. (Not marked override: some cores' Print has no
  // virtual flush.)
  void flush();
  // Takes what is ready to send (used by IoTAPS.run()).
  bool take(String &key, String &text);

 private:
  String key_;
  String line_;
  String pending_;
};

// Runs functions every so often from loop(), without delay(): up to 16 timers.
class IoTAPSTimer {
 public:
  typedef std::function<void()> Callback;
  static const int MAX_TIMERS = 16;
  // A timer id (0..15), or -1 when all 16 are in use.
  int setInterval(unsigned long ms, Callback callback);
  int setTimeout(unsigned long ms, Callback callback);
  int setTimer(unsigned long ms, Callback callback, unsigned int times);
  void deleteTimer(int id);
  void restartTimer(int id);
  void enable(int id);
  void disable(int id);
  bool isEnabled(int id) const;
  int getNumTimers() const;
  // Library v1: a new period from now on (the next run one period after this call); the time
  // until the next run (-1: no such timer); run it now (a timeout then is spent, an interval
  // starts its period again); enabled <-> disabled; all at once.
  bool changeInterval(int id, unsigned long ms);
  long remainingTime(int id) const;
  void executeNow(int id);
  void toggle(int id);
  void enableAll();
  void disableAll();
  void run();

 private:
  struct Slot {
    Callback callback;
    unsigned long interval = 0;
    unsigned long last = 0;
    unsigned int remaining = 0;  // 0: forever
    bool used = false;
    bool enabled = false;
  };
  int add(unsigned long ms, Callback callback, unsigned int times);
  Slot slots_[MAX_TIMERS];
};

// The time in the device's time zone (IoTAPS.localTime(), Library v1): the zone chosen on the
// device's Settings tab, else the organization's, daylight saving included.
struct IoTAPSLocalTime {
  bool valid = false;  // false until the board's clock is set
  int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
  int weekday = 0;          // 1 = Monday ... 7 = Sunday, as TimeInputParam's days
  long utcOffsetSeconds = 0;  // east of Greenwich positive, daylight saving included
  bool dst = false;
  time_t utc = 0;           // seconds since 1970
  int minuteOfDay() const { return hour * 60 + minute; }
};
// Remote log levels, most severe first.
enum IoTAPSLogLevel : uint8_t { IOTAPS_LOG_ERROR = 1, IOTAPS_LOG_WARN = 2, IOTAPS_LOG_INFO = 3, IOTAPS_LOG_DEBUG = 4 };

class IoTAPSClass {
 public:
  // Wi-Fi boards: connects in the background from run(); returns at once unless the board has
  // no connection yet (then it waits for the console over USB).
  void begin(const char *ssid, const char *password, const IoTAPSConfig &config);
  // IoTAPS Library v1: Wi-Fi, the device ID and the secret, everything else built in.
  //   IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, "dev_7k2m9qx4hp", "k3Fq9x...");
  void begin(const char *ssid, const char *password, const char *deviceId, const char *secret);
  // The #define style (IOTAPS_DEVICE_ID and IOTAPS_DEVICE_SECRET above the include): the board's
  // Wi-Fi, else the networks of addNetwork() or the board's own (saved Wi-Fi, Ethernet, cellular,
  // Linux). Without IOTAPS_DEVICE_ID this does not compile.
  template <int HasId = IOTAPS_SKETCH_HAS_ID>
  void begin() {
    static_assert(HasId == 1, "IoTAPS.begin() needs #define IOTAPS_DEVICE_ID \"dev_...\" and #define "
                              "IOTAPS_DEVICE_SECRET \"...\" above #include <IoTAPS.h> (the device's Connect tab)");
    beginDefined(nullptr, nullptr, nullptr);
  }
  template <int HasId = IOTAPS_SKETCH_HAS_ID>
  void begin(iotaps::Network &network) {
    static_assert(HasId == 1, "IoTAPS.begin(network) needs #define IOTAPS_DEVICE_ID \"dev_...\" and #define "
                              "IOTAPS_DEVICE_SECRET \"...\" above #include <IoTAPS.h> (the device's Connect tab)");
    beginDefined(nullptr, nullptr, &network);
  }
  // Any network: an Ethernet or GSM/LTE adapter (IoTAPSEthernet.h, IoTAPSCellular.h), or the
  // board's own Wi-Fi.
  void begin(iotaps::Network &network, const IoTAPSConfig &config);
  void begin(iotaps::Network &network, const char *deviceId, const char *secret);
  // Several networks, tried in the order added (at most 4): Wi-Fi, then Ethernet, then cellular.
  //   IoTAPS.addNetwork(IoTAPS.wifi()).addNetwork(ethernet).addNetwork(cellular);
  //   IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, DEVICE_ID, SECRET);   // or begin(DEVICE_ID, SECRET)
  // The begin() calls without a network use them (failoverMs, failbackMs; src/iotaps/MultiNetwork.h).
  IoTAPSClass &addNetwork(iotaps::Network &network);
  // More Wi-Fi networks the board may join (1.0.2), beside begin()'s: at most 4, before begin().
  // With several, the board joins one in reach and moves on when it is gone, or when IoTAPS stays
  // out of reach over it; the networks Wi-Fi setup saves (the hotspot page, Bluetooth, USB; at
  // most 5) are among them, and go first (README, "Several Wi-Fi networks").
  //   IoTAPS.addWifi("Office", "office-password").addWifi("Phone", "hotspot-password");
  IoTAPSClass &addWifi(const char *ssid, const char *password);
  // The board's own Wi-Fi, for addNetwork(); on a board without Wi-Fi a network that never comes up.
  iotaps::Network &wifi();
  // Two texts. With IOTAPS_DEVICE_ID defined (and these not that ID): the Wi-Fi's name and
  // password, as in begin(WIFI_SSID, WIFI_PASSWORD). Otherwise, as before: the device ID and the
  // secret, over the networks added with addNetwork() (Ethernet, cellular; with Wi-Fi among them
  // use begin(ssid, password, deviceId, secret)).
  void begin(const char *first, const char *second);
  // What begin() and begin(network) run (not called directly).
  void beginDefined(const char *ssid, const char *password, iotaps::Network *network);
  // Call from loop() as often as possible.
  void run();
  // Waits like delay(), and keeps the connection to IoTAPS alive meanwhile where the network runs
  // inside run() (ESP8266 and other boards without a network task): pings, the heartbeat and
  // queued values still go out. Command handlers wait for the next IoTAPS.run(). With a network
  // task (ESP32...) it is a plain delay() (1.0.2).
  void delay(unsigned long ms);
  // Connected to IoTAPS (the broker accepted the connection and the subscriptions).
  bool connected() const;
  // True when the network runs in its own task (see IoTAPSConfig::backgroundNetwork).
  bool backgroundNetwork() const;
  // The connection in use (compiled in, or saved by the console).
  String deviceName() const;
  String deviceId() const;

  // Queues a value; queued values go out together at most once per publishIntervalMs, or per
  // the device's "Send every" when IoTAPS sets one (latest value per key). Values written
  // inside a command handler go out at once.
  void virtualWrite(IoTAPSVirtualPin pin, const IoTAPSValue &value);
  void virtualWrite(const char *key, const IoTAPSValue &value);
  void virtualWrite(const String &key, const IoTAPSValue &value) { virtualWrite(key.c_str(), value); }
  // Several values as one: virtualWrite(V3, x, y, z) sends "x,y,z" (a joystick, a GPS fix; the
  // handler reads them back with param[0], param[1]...). A text with a comma in it splits there.
  template <typename... More>
  void virtualWrite(IoTAPSVirtualPin pin, const IoTAPSValue &first, const IoTAPSValue &second, const More &...more) {
    virtualWrite(pin, IoTAPSValue(join({first, second, IoTAPSValue(more)...})));
  }
  template <typename... More>
  void virtualWrite(const char *key, const IoTAPSValue &first, const IoTAPSValue &second, const More &...more) {
    virtualWrite(key, IoTAPSValue(join({first, second, IoTAPSValue(more)...})));
  }
  // Like virtualWrite, and the next envelope goes out at once (a button press, an alarm).
  void virtualWriteNow(IoTAPSVirtualPin pin, const IoTAPSValue &value);
  void virtualWriteNow(const char *key, const IoTAPSValue &value);
  // Values taken together at one moment: everything written between beginGroup() and endGroup()
  // goes out as one envelope stamped with that time (measured_at; milliseconds since 1970, or
  // now). IoTAPS stores it at that time when it is at most 7 days old. At most 8 groups wait
  // while the board is offline (kept in flash with the offline readings where the board keeps
  // them).
  void beginGroup();
  void beginGroup(unsigned long long epochMs);
  void endGroup();
  // A line for the device's Logs tab, at most 512 characters; printed on Serial too.
  // Sent when IoTAPS asks for that level (Settings, "Remote logs"), at most 20 lines a
  // second; up to 16 lines wait while the board is offline.
  void log(IoTAPSLogLevel level, const char *text);
  void log(const char *text) { log(IOTAPS_LOG_INFO, text); }
  void logf(IoTAPSLogLevel level, const char *format, ...) __attribute__((format(printf, 3, 4)));
  // An attribute (text up to 256 characters), sent with the next envelope.
  void setAttribute(const char *name, const String &value);

  // A handler for commands on a key, besides IOTAPS_WRITE.
  void onWrite(IoTAPSVirtualPin pin, IoTAPSWriteHandler handler);
  void onWrite(const char *key, IoTAPSWriteHandler handler);
  // Runs the key's handler again with the last command received for it (commands are kept by
  // IoTAPS and arrive after every reconnection anyway).
  void syncVirtual(IoTAPSVirtualPin pin);
  void syncVirtual(const char *key);
  // Asks IoTAPS for the current value of every datastream that syncs on reconnect (Library v1):
  // they come again as commands and run their handlers, as after a reconnection. Keys whose
  // datastream says "Sync on reconnect: off" are not kept by IoTAPS and do not come back.
  // Offline, it waits for the next connection, which brings them anyway.
  void syncAll();
  // -- Events, widget properties, metadata, local time and viewers -------------------------------
  // Available with device-ID login (v1/d/<device ID>/...); ignored with custom topic logins.
  // An event for the device's Timeline: a code from the device type's Events tab (letters, digits
  // and _, at most 50) and an optional text (256 characters). A code the type marks "Notify"
  // opens an incident (the bell, email, push, webhooks) until resolveEvent(code) or
  // resolveAllEvents(); codes the type does not declare are kept as Info. Up to 16 wait while the
  // board is offline and go later with the time they happened. false: not queued (a code that
  // does not fit, 16 waiting already, or non-device-ID login).
  bool logEvent(const char *code, const char *text = nullptr);
  bool resolveEvent(const char *code);
  bool resolveAllEvents();
  // How the widgets of a key look, set from the sketch: "label" (60 characters), "color" (a
  // palette name such as "red", or "#rrggbb"), "disabled" and "hidden" (true or false),
  // "on_label" and "off_label" (40), and "menu_labels": setProperty(V2, "menu_labels", "Off",
  // "Low", "High"). IoTAPS keeps the latest of each; the latest waits while offline.
  void setProperty(IoTAPSVirtualPin pin, const char *property, const IoTAPSValue &value);
  void setProperty(const char *key, const char *property, const IoTAPSValue &value);
  template <typename... More>
  void setProperty(IoTAPSVirtualPin pin, const char *property, const IoTAPSValue &first, const IoTAPSValue &second,
                   const More &...more) {
    setPropertyList(pinKeyOf(pin).c_str(), property, {first, second, IoTAPSValue(more)...});
  }
  template <typename... More>
  void setProperty(const char *key, const char *property, const IoTAPSValue &first, const IoTAPSValue &second,
                   const More &...more) {
    setPropertyList(key, property, {first, second, IoTAPSValue(more)...});
  }
  void setPropertyList(const char *key, const char *property, std::initializer_list<IoTAPSValue> values);
  // The device's metadata (the device type's Metadata tab, the values on the device's Settings
  // tab): each field's value arrives in IOTAPS_METADATA(field) after every connection and when a
  // person changes it. syncMetadata() asks for them all again. setMetadata() changes one from the
  // board (a serial number it reads from its chip); IoTAPS keeps it, as far as the field takes it.
  void syncMetadata();
  void setMetadata(const char *field, const IoTAPSValue &value);
  // The time in the device's time zone (valid once the board's clock is set). UTC until the
  // board has heard its zone from IoTAPS since it started.
  IoTAPSLocalTime localTime() const;
  String timeZone() const;
  // Whether someone watches the device on a dashboard now (IOTAPS_VIEWER_CONNECTED() and
  // IOTAPS_VIEWER_DISCONNECTED() run when that changes): send fast values only then.
  bool viewerConnected();
  static String pinKeyOf(IoTAPSVirtualPin pin);
  // Kept so that older sketches compile: IoTAPS no longer sends a pin setup (Library v1), and the
  // handler is never called.
  [[deprecated("IoTAPS no longer sends a pin setup: remove onSetup()")]] void onSetup(IoTAPSSetupHandler handler);
  // Wi-Fi setup windows (IoTAPSConfig::configTimeoutMs, configSkipLimit); before or after begin().
  void setConfigTimeout(unsigned long ms);
  void setConfigSkipLimit(uint8_t windows);
  // What the board is doing, and a handler run from run() when that changes.
  IoTAPSState state() const;
  const char *stateName() const;
  static const char *stateName(IoTAPSState state);
  void onStateChange(std::function<void(IoTAPSState)> handler);
  // The serial console's commands (IoTAPSConfig::console).
  IoTAPSConsole &console();
  // Sends what is queued, says goodbye to the broker and restarts the board.
  void restart();
  // The device type compiled in (IOTAPS_TEMPLATE_ID; empty: none).
  String templateId() const;

  IoTAPSTerminal terminal;

  static String join(std::initializer_list<IoTAPSValue> values);
};

extern IoTAPSClass IoTAPS;

// -- Hooks a sketch may define (the library's defaults are weak) -------------------------------
// With backgroundNetwork they are called from the network task: keep them short, and read
// only values the sketch updates in one store (a bool, an int).
// May an update over the air start now? Asked from run() while an order waits; the download
// restarts the board when it succeeds. Default: always.
bool iotapsOtaAllowed();
// May the USB console's Set up / Forget act now (both restart the board)? Default: always.
bool iotapsConsoleAllowed();
// An update failed; the board did not restart and keeps running.
void iotapsOtaFailed();
// May the library restart the board now to heal itself (TLS without memory for its handshake,
// tlsMemoryRestart; 1.0.2)? false: not now, asked again at the next chance. Default: always.
// Going offline alone never restarts the board unless offlineRestartMs asks for it.
bool iotapsRestartAllowed();
// Closes the connection and starts the network again; run() then reconnects. Never restarts.
void iotapsResetLink();

// -- Registration behind the macros (not called directly) ------------------------------------

// The sketch's #defines, handed to the library before setup() runs (one per file that defines
// them above the include).
struct IoTAPSBoardRow {
  int led;
  uint8_t ledKind;
  int button;
  uint8_t rank;     // 3: IOTAPS_STATUS_LED or IOTAPS_SETUP_BUTTON, 2: a preset of the sketch, 1: the board
                    // chosen in the IDE, 0: none of them
  int builtinLed;   // the core's LED_BUILTIN (-1: none), for a led of -2
};
// The status LED's drivers: PWM (the running wave on a plain LED, analogWrite) and an addressable
// RGB LED (the ESP32 core's rgbLedWrite). The sketch's file names only those its board uses, so
// the others are not linked (about 9 KB and 13 KB on an ESP32).
struct IoTAPSLedDrivers {
  void (*pwm)(int pin, uint8_t value);
  void (*rgb)(int pin, uint8_t r, uint8_t g, uint8_t b);
};
struct IoTAPSDefines {
  IoTAPSDefines(const char *deviceId, const char *secret, const char *firmware, const char *templateId, Print *print,
                void (*dump)(const char *direction, const char *topic, const char *payload, size_t length),
                IoTAPSBoardRow board, bool (*console)(const String &line), IoTAPSLedDrivers leds,
                const char *defaultHost = nullptr, uint16_t defaultPort = 0, const char *defaultRootCa = nullptr);
};
namespace iotaps {
// The console's built-in commands; a sketch with IOTAPS_NO_CONSOLE never refers to them, so the
// linker leaves them out.
bool builtInCommand(const String &line);
void debugDump(const char *direction, const char *topic, const char *payload, size_t length);
void ledPwm(int pin, uint8_t value);
void ledRgb(int pin, uint8_t r, uint8_t g, uint8_t b);
}  // namespace iotaps

// IOTAPS_EVERY_N_MILLIS(500) { ... } in loop(): the block runs once every 500 ms (the first time
// 500 ms after loop() first came by), without delay() or a timer.
class IoTAPSEveryN {
 public:
  explicit IoTAPSEveryN(unsigned long ms) : period_(ms), last_(millis()) {}
  bool ready() {
    unsigned long now = millis();
    if (now - last_ < period_) return false;
    last_ = now;
    return true;
  }

 private:
  unsigned long period_;
  unsigned long last_;
};
#define IOTAPS_CAT_(a, b) a##b
#define IOTAPS_CAT(a, b) IOTAPS_CAT_(a, b)
#define IOTAPS_EVERY_N_MILLIS(ms)                                                             \
  static IoTAPSEveryN IOTAPS_CAT(iotaps_every_, __LINE__)((unsigned long)(ms));               \
  if (IOTAPS_CAT(iotaps_every_, __LINE__).ready())
#define IOTAPS_EVERY_N_SECONDS(s) IOTAPS_EVERY_N_MILLIS((unsigned long)(s) * 1000UL)
#define IOTAPS_EVERY_N_MINUTES(m) IOTAPS_EVERY_N_MILLIS((unsigned long)(m) * 60000UL)
#define IOTAPS_EVERY_N_HOURS(h) IOTAPS_EVERY_N_MILLIS((unsigned long)(h) * 3600000UL)
struct IoTAPSWriteRegistrar {
  IoTAPSWriteRegistrar(const char *key, void (*handler)(const IoTAPSParam &));
  const char *key;
  void (*handler)(const IoTAPSParam &);
  IoTAPSWriteRegistrar *next;
  static IoTAPSWriteRegistrar *head;
};

struct IoTAPSEventRegistrar {
  enum Event : uint8_t { Connected, Disconnected, ViewerConnected, ViewerDisconnected };
  IoTAPSEventRegistrar(Event event, void (*handler)());
  // The viewer's events (Library v1): also asks IoTAPS to say when someone watches.
  IoTAPSEventRegistrar(Event event, void (*handler)(), bool viewer);
  Event event;
  void (*handler)();
  IoTAPSEventRegistrar *next;
  static IoTAPSEventRegistrar *head;
};
typedef IoTAPSEventRegistrar IoTAPSConnectedRegistrar;

// IOTAPS_METADATA(field) (Library v1): the field's value, after every connection and on change.
struct IoTAPSMetadataRegistrar {
  IoTAPSMetadataRegistrar(const char *field, void (*handler)(const IoTAPSParam &));
  const char *field;
  void (*handler)(const IoTAPSParam &);
  IoTAPSMetadataRegistrar *next;
  static IoTAPSMetadataRegistrar *head;
};
struct IoTAPSDefaultRegistrar {
  explicit IoTAPSDefaultRegistrar(void (*handler)(const char *key, const IoTAPSParam &));
  static void (*handler)(const char *key, const IoTAPSParam &);
};

// A command handler for a virtual pin or a named key: IOTAPS_WRITE(V10) { param.asInt(); }
#define IOTAPS_WRITE(key)                                                                     \
  static void iotaps_write_##key(const IoTAPSParam &param);                                   \
  static IoTAPSWriteRegistrar iotaps_write_registrar_##key(#key, iotaps_write_##key);         \
  static void iotaps_write_##key(const IoTAPSParam &param)

// Every command no other handler took: IOTAPS_WRITE_DEFAULT() { Serial.println(key); }
#define IOTAPS_WRITE_DEFAULT()                                                                \
  static void iotaps_write_default(const char *key, const IoTAPSParam &param);               \
  static IoTAPSDefaultRegistrar iotaps_write_default_registrar(iotaps_write_default);         \
  static void iotaps_write_default(const char *key, const IoTAPSParam &param)

// Runs from IoTAPS.run() (in loop()) after every connection to IoTAPS (once per file).
#define IOTAPS_CONNECTED()                                                                    \
  static void iotaps_connected_handler();                                                     \
  static IoTAPSEventRegistrar iotaps_connected_registrar(IoTAPSEventRegistrar::Connected,     \
                                                         iotaps_connected_handler);           \
  static void iotaps_connected_handler()

// Runs from IoTAPS.run() once every time an established connection is lost (once per file).
#define IOTAPS_DISCONNECTED()                                                                 \
  static void iotaps_disconnected_handler();                                                  \
  static IoTAPSEventRegistrar iotaps_disconnected_registrar(IoTAPSEventRegistrar::Disconnected, \
                                                            iotaps_disconnected_handler);     \
  static void iotaps_disconnected_handler()

// The device's metadata field (Library v1): IOTAPS_METADATA(serial) { Serial.println(param.asString()); }
// Runs from IoTAPS.run() after every connection and whenever a person changes the value.
#define IOTAPS_METADATA(field)                                                                \
  static void iotaps_metadata_##field(const IoTAPSParam &param);                              \
  static IoTAPSMetadataRegistrar iotaps_metadata_registrar_##field(#field, iotaps_metadata_##field); \
  static void iotaps_metadata_##field(const IoTAPSParam &param)
// Runs from IoTAPS.run() when someone starts watching the device on a dashboard, and when the
// last one has stopped (20 s later, so a page that reloads does not count) (Library v1).
#define IOTAPS_VIEWER_CONNECTED()                                                             \
  static void iotaps_viewer_connected_handler();                                              \
  static IoTAPSEventRegistrar iotaps_viewer_connected_registrar(IoTAPSEventRegistrar::ViewerConnected, \
                                                                iotaps_viewer_connected_handler, true); \
  static void iotaps_viewer_connected_handler()
#define IOTAPS_VIEWER_DISCONNECTED()                                                          \
  static void iotaps_viewer_disconnected_handler();                                           \
  static IoTAPSEventRegistrar iotaps_viewer_disconnected_registrar(IoTAPSEventRegistrar::ViewerDisconnected, \
                                                                   iotaps_viewer_disconnected_handler, true); \
  static void iotaps_viewer_disconnected_handler()
#include "iotaps/Ports.h"

// In the sketch's file (the library's own files define IOTAPS_LIBRARY_SOURCE): its #defines, its
// board's LED and button, and the console.
#if !defined(IOTAPS_LIBRARY_SOURCE)
#if defined(LED_BUILTIN) && !defined(IOTAPS_LINUX)
#define IOTAPS_BUILTIN_LED ((int)LED_BUILTIN)
#else
#define IOTAPS_BUILTIN_LED (-1)
#endif
// The #define style's own choice: #define IOTAPS_STATUS_LED <GPIO, or -1 for none> (with
// IOTAPS_STATUS_LED_KIND IOTAPS_LED_LOW or IOTAPS_LED_RGB) and #define IOTAPS_SETUP_BUTTON <GPIO,
// or -1>, above the include; an IoTAPSConfig's statusLed* and setupButton fields still win.
#if !defined(IOTAPS_STATUS_LED)
#define IOTAPS_STATUS_LED (-3)
#endif
#if !defined(IOTAPS_STATUS_LED_KIND)
#define IOTAPS_STATUS_LED_KIND IOTAPS_LED_HIGH
#endif
#if !defined(IOTAPS_SETUP_BUTTON)
#define IOTAPS_SETUP_BUTTON (-3)
#endif
inline IoTAPSBoardRow iotapsChosenBoard(IoTAPSBoardRow row, int led, int kind, int button) {
  if (led != -3) {
    row.led = led;
    row.ledKind = (uint8_t)kind;
    row.rank = 3;
  }
  if (button != -3) {
    row.button = button;
    row.rank = 3;
  }
  return row;
}
static IoTAPSDefines iotaps_sketch_defines(
#if defined(IOTAPS_DEVICE_ID)
    IOTAPS_DEVICE_ID, IOTAPS_DEVICE_SECRET,
#else
    nullptr, nullptr,
#endif
#if defined(IOTAPS_FIRMWARE)
    IOTAPS_FIRMWARE,
#else
    nullptr,
#endif
#if defined(IOTAPS_TEMPLATE_ID)
    IOTAPS_TEMPLATE_ID,
#else
    nullptr,
#endif
#if defined(IOTAPS_PRINT)
    &IOTAPS_PRINT,
#else
    nullptr,
#endif
#if defined(IOTAPS_DEBUG)
    &iotaps::debugDump,
#else
    nullptr,
#endif
    iotapsChosenBoard(IoTAPSBoardRow{IOTAPS_BOARD_ROW, IOTAPS_BOARD_RANK, IOTAPS_BUILTIN_LED}, IOTAPS_STATUS_LED,
                      IOTAPS_STATUS_LED_KIND, IOTAPS_SETUP_BUTTON),
#if defined(IOTAPS_NO_CONSOLE)
    nullptr,
#else
    &iotaps::builtInCommand,
#endif
    IoTAPSLedDrivers{
// PWM where a plain LED shows the state (the board's, or IOTAPS_STATUS_LED), on the ESP cores.
#if (defined(ESP32) || defined(ESP8266) || defined(IOTAPS_HOST_TEST)) && !defined(IOTAPS_NO_LED_PWM) && \
    ((IOTAPS_STATUS_LED == -3 && !IOTAPS_BOARD_LED_RGB) || (IOTAPS_STATUS_LED != -3 && IOTAPS_STATUS_LED_KIND != IOTAPS_LED_RGB))
        &iotaps::ledPwm,
#else
        nullptr,
#endif
// rgbLedWrite where an addressable LED does (core 3 and later).
#if defined(ESP32) && defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3 && \
    ((IOTAPS_STATUS_LED == -3 && IOTAPS_BOARD_LED_RGB) || (IOTAPS_STATUS_LED != -3 && IOTAPS_STATUS_LED_KIND == IOTAPS_LED_RGB))
        &iotaps::ledRgb},
#else
        nullptr},
#endif
#if defined(IOTAPS_DEFAULT_HOST)
    IOTAPS_DEFAULT_HOST,
#else
    nullptr,
#endif
#if defined(IOTAPS_DEFAULT_PORT)
    (uint16_t)(IOTAPS_DEFAULT_PORT),
#else
    0,
#endif
#if defined(IOTAPS_DEFAULT_ROOT_CA)
    IOTAPS_DEFAULT_ROOT_CA
#else
    nullptr
#endif
);
#endif
#endif  // Tier 1
