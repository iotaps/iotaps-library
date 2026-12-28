// The IoTAPS core: connection, presence and heartbeat, the link watchdog, batching, commands,
// setup protocol 1 and updates over the air. Board code lives behind the ports (Ports.h).
//
// Going offline never stops the sketch. The work is split in two:
// - the network step (the console, connecting, TLS, MQTT, publishing, updates) may wait for the
//   network. It runs in a task of its own where the board has one (Platform::startTask), else
//   inside IoTAPS.run() with every wait bounded;
// - the sketch step (command handlers, IOTAPS_CONNECTED/DISCONNECTED, the setup handler, the
//   terminal) never waits and always runs inside IoTAPS.run(), in loop().
// They share only the outbox (values and attributes to send), the inbox (commands, the setup,
// events) and a few requests, under Platform::lock(). Everything else belongs to the network.
#define IOTAPS_LIBRARY_SOURCE  // IoTAPS.h: this is the library, not a sketch
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "../IoTAPS.h"
#include "Logo.h"
#include "MultiNetwork.h"
#include "OfflineLog.h"
#include "Ota.h"
#include "SetupCode.h"
#include "WifiChange.h"
#include "WifiList.h"
#if defined(ARDUINO_ARCH_MBED)
#include <mbed.h>  // set_time
#endif
#include "Protocol.h"

using namespace iotaps;
namespace P = iotaps::protocol;

IoTAPSClass IoTAPS;

// -- The sketch's #defines (Library v1) ---------------------------------------------------------
// Filled by IoTAPSDefines objects before setup() runs; constant-initialized, so the order in
// which the files' static objects are made does not matter.
namespace {
struct SketchDefines {
  const char *deviceId;
  const char *secret;
  const char *firmware;
  const char *templateId;
  Print *print;
  void (*dump)(const char *direction, const char *topic, const char *payload, size_t length);  // IOTAPS_DEBUG
  IoTAPSBoardRow board;  // the status LED and the setup button (Boards.h)
  bool (*console)(const String &line);  // the built-in commands; nullptr: IOTAPS_NO_CONSOLE
  IoTAPSLedDrivers leds;                // nullptr: not linked for this board
};
SketchDefines defines = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, {-1, IOTAPS_LED_HIGH, -1, 0, -1}, nullptr,
                         {nullptr, nullptr}};
}  // namespace

IoTAPSDefines::IoTAPSDefines(const char *deviceId, const char *secret, const char *firmware, const char *templateId,
                             Print *print, void (*dump)(const char *, const char *, const char *, size_t),
                             IoTAPSBoardRow board, bool (*console)(const String &line), IoTAPSLedDrivers leds,
                             const char *defaultHost, uint16_t defaultPort, const char *defaultRootCa) {
  if (deviceId != nullptr) {
    defines.deviceId = deviceId;
    defines.secret = secret;
  }
  if (firmware != nullptr) defines.firmware = firmware;
  if (templateId != nullptr) defines.templateId = templateId;
  if (print != nullptr) defines.print = print;
  if (dump != nullptr) defines.dump = dump;
  // Several files: a preset beats the IDE's board, which beats neither, whatever the order.
  if (board.rank >= defines.board.rank) defines.board = board;
  if (console != nullptr) defines.console = console;
  if (leds.pwm != nullptr) defines.leds.pwm = leds.pwm;
  if (leds.rgb != nullptr) defines.leds.rgb = leds.rgb;
  P::setDefaults(defaultHost, defaultPort, defaultRootCa);
}

namespace iotaps {
// IOTAPS_DEBUG: every message in and out on the library's text output, the payload cut at 300
// bytes; a new secret (.../rotate) is never shown. Linked only into sketches that define it.
void debugDump(const char *direction, const char *topic, const char *payload, size_t length) {
  Print &out = textOut();
  out.print("[MQTT] ");
  out.print(direction);
  out.print(' ');
  out.print(topic);
  out.print(' ');
  if (strstr(topic, "/rotate") != nullptr) {
    out.println("(a new secret: not shown)");
    return;
  }
  size_t shown = length < 300 ? length : 300;
  out.write((const uint8_t *)payload, shown);
  if (shown < length) out.print("...");
  out.println();
}

void ledPwm(int pin, uint8_t value) {
#if defined(ESP32) || defined(ESP8266) || defined(IOTAPS_HOST_TEST)
  analogWrite(pin, value);
#else
  digitalWrite(pin, value >= 128 ? HIGH : LOW);
#endif
}
void ledRgb(int pin, uint8_t r, uint8_t g, uint8_t b) {
#if defined(ESP32) && defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  rgbLedWrite(pin, r, g, b);
#else
  (void)pin, (void)r, (void)g, (void)b;
#endif
}
}  // namespace iotaps

namespace iotaps {
Print &textOut() { return defines.print != nullptr ? *defines.print : (Print &)Serial; }
}  // namespace iotaps
// -- Hooks and board defaults the sketch or a board adapter replaces ------------------------

__attribute__((weak)) bool iotapsOtaAllowed() { return true; }
__attribute__((weak)) bool iotapsConsoleAllowed() { return true; }
__attribute__((weak)) void iotapsOtaFailed() {}
__attribute__((weak)) bool iotapsRestartAllowed() { return true; }
namespace iotaps {
__attribute__((weak)) SetupPortal *wifiSetupPortal() { return nullptr; }
__attribute__((weak)) SetupPortal *bleSetupPortal() { return nullptr; }
__attribute__((weak)) Updater *boardUpdater() { return nullptr; }
}  // namespace iotaps

// Linux links the library as an archive: a weak default here would keep LinuxPlatform.o out of
// the program, so Linux (and the host tests) provide platform() and defaultNetwork() always.
#if !defined(IOTAPS_LINUX)
namespace iotaps {
namespace {
// A board without an adapter: no storage, no updates, no restart.
class GenericPlatform : public Platform {
 public:
  const char *chip() override { return "arduino"; }
  uint32_t random32() override { return ((uint32_t)random(0x10000) << 16) ^ (uint32_t)random(0x10000) ^ micros(); }
  void restart() override {
    textOut().println("IoTAPS: this board cannot restart itself; reset it");
    for (;;) delay(1000);
  }
};
}  // namespace

__attribute__((weak)) Platform &platform() {
  static GenericPlatform generic;
  return generic;
}
__attribute__((weak)) Network *defaultNetwork() { return nullptr; }
}  // namespace iotaps
#endif

namespace {

const unsigned long LISTEN_AT_START_MS = 1500;  // the console resets the board, then says hello
const unsigned long HOLD_FOR_CONSOLE_MS = 120000;
const unsigned long READY_EVERY_MS = 3000;      // "not set up yet" reminders on the serial port
const unsigned long MAX_BACKOFF_MS = 30000;
const unsigned long STABLE_LINK_MS = 60000;  // a shorter connection does not reset the backoff
const unsigned long RECONNECT_SPREAD_MS = 5000;  // the first retry after a stable link (1.0.2)
// A link the network reports down while connected (a Wi-Fi drop) closes the session after this
// grace (a roam); the link is asked at most every LINK_CHECK_MS (1.0.2).
const unsigned long LINK_DOWN_GRACE_MS = 3000;
// Several Wi-Fi networks (1.0.2): this long up without reaching IoTAPS over it, the others go first.
const unsigned long WIFI_NO_IOTAPS_MS = 300000;
// A Wi-Fi change from IoTAPS (1.0.2): IoTAPS reached over the new network within this, or back.
const unsigned long WIFI_CHANGE_TRIAL_MS = 90000;
const unsigned long LINK_CHECK_MS = 250;
// TLS without memory for its handshake: mbedTLS (ESP32) and BearSSL (ESP8266, Pico W, SSLClient)
// say so with these; this many in a row since the last connection restart the board (1.0.2).
const int TLS_NO_MEMORY_MBEDTLS = -32512;
const int TLS_NO_MEMORY_BEARSSL = -1000;
const uint8_t TLS_MEMORY_FAILURES = 5;
// Wi-Fi setup (1.0.2): a network sent from the page or over Bluetooth is joined for at most
// SETUP_TRY_MS before it is kept. After SETUP_CODE_TRIES wrong setup codes in a row none is checked
// for SETUP_LOCK_MS, then twice as long after each next run of them, at most SETUP_LOCK_MAX_MS
// (a board without Wi-Fi keeps setup open for good); closing setup starts over.
const unsigned long SETUP_TRY_MS = 20000;
const uint8_t SETUP_CODE_TRIES = 5;
const unsigned long SETUP_LOCK_MS = 30000;
const unsigned long SETUP_LOCK_MAX_MS = 900000;
// Once the board joined a network sent from the hotspot's page, the hotspot stays up to
// SETUP_LINGER_MS while the board reaches IoTAPS, then SETUP_ONLINE_MS for the page to say so.
const unsigned long SETUP_LINGER_MS = 30000;
const unsigned long SETUP_ONLINE_MS = 5000;
// A crash loop (1.0.2): this many watchdog or crash restarts in a row, each within CRASH_WINDOW_S
// of starting. An update that crash-loops before it has once run that long goes back.
const uint32_t CRASH_WINDOW_S = 120;
const unsigned long CRASH_LOOP = 3;
const char *const UPDATED_TO = "updated to ";  // the outcome a finished download leaves
// Memory below the chip's floor this long restarts the board (lowMemoryRestart, 1.0.2); checked
// once a second.
const unsigned long LOW_MEMORY_MS = 600000;
const unsigned long MEMORY_CHECK_MS = 1000;
// Brownout restarts in a row, each soon after starting, lower the Wi-Fi's transmit power one step
// of these (dBm), kept in the store (1.0.2). The radio's peaks are what a weak supply cannot carry.
const uint8_t BROWNOUTS_TO_LOWER = 2;
const uint8_t TX_STEPS_DBM[] = {17, 15, 13, 11};
const uint8_t TX_STEPS = sizeof(TX_STEPS_DBM);
const float FULL_TX_DBM = 19.5f;  // the ESP32 driver's highest setting (WIFI_POWER_19_5dBm)
// The keepalive IoTAPSConfig starts with, and the most IoTAPS's broker takes (Mosquitto
// max_keepalive): above it an MQTT 3.1.1 CONNECT is refused with CONNACK 2 (1.0.2).
const uint16_t LIBRARY_KEEPALIVE_S = 45;
const uint16_t BROKER_MAX_KEEPALIVE_S = 300;
const unsigned long CLOCK_HTTP_AFTER_MS = 15000;
const unsigned long CLOCK_HTTP_RETRY_MS = 20000;
const unsigned long CLOCK_HTTP_TIMEOUT_MS = 4000;
// System telemetry from a quiet sketch (every 60 s by default; overridden by device Settings).
const unsigned long BOARD_EVERY_MS = 60000;
const unsigned long TASK_PAUSE_MS = 2;       // between two network steps in the task
const unsigned long RESTART_WAIT_MS = 5000;  // restart(): the network task says goodbye first
const size_t MAX_WAITING_KEYS = P::MAX_METRICS * 4;  // the latest value of up to 256 keys
const size_t MAX_HANDLERS = 32;
const uint8_t MAX_GROUPS = 8;  // beginGroup/endGroup envelopes waiting to go (Library v1)
// firmware, fw_features, iotaps_sdk, chip, reset_reason, heartbeat_s, keepalive_s, template_id
const size_t BUILT_IN_ATTRIBUTES = 8;
const size_t MQTT_OVERHEAD = 10;       // fixed header, topic length and packet id of a PUBLISH
#if defined(ESP8266)
const size_t MQTT_BUFFER = 2048;
const size_t MAX_SERIAL_LINE = 6144;
#elif defined(ARDUINO_ARCH_SAMD) || defined(ARDUINO_ARCH_RENESAS)
const size_t MQTT_BUFFER = 2048;  // 32 KB of RAM (SAMD21: TLS on the board; UNO R4: 4 KB less than 4096)
const size_t MAX_SERIAL_LINE = 512;
#elif defined(IOTAPS_LINUX)
const size_t MQTT_BUFFER = 16384;
const size_t MAX_SERIAL_LINE = 8192;
#else
const size_t MQTT_BUFFER = 4096;
const size_t MAX_SERIAL_LINE = 8192;  // the console's connection message, certificate included
#endif

struct Handler {
  String key;
  IoTAPSWriteHandler handler;
};
// Events, widget properties, metadata and the viewer: made when the
// sketch first uses one of them, and reached from the rest of the library only through
// `extrasHooks`, so a sketch that uses none links none of their code.
struct Extras {
  static const uint8_t MAX_EVENTS = 16;
  String eventsTopic, propsTopic, metaTopic, viewerTopic;
  // -- Shared (under the lock) ---------------------------------------------------------------
  String events[MAX_EVENTS];  // event payloads waiting, oldest first
  uint8_t eventCount = 0;
  JsonDocument props;         // key -> {property: value} not sent yet
  JsonDocument meta;          // every metadata value as last heard or set
  JsonDocument metaPending;   // setMetadata() values not sent yet
  JsonDocument metaHeard;     // values for the sketch's IOTAPS_METADATA handlers
  bool metaFresh = true;      // the next copy runs the handlers, whoever sent it
  bool metaKnown = false;     // a copy arrived on this connection
  bool metaResubscribe = false, viewerSubscribe = false;  // in the next network turn
  String viewerChanges;       // '1' and '0' for the sketch's viewer handlers, oldest first
  // The device's time zone and its POSIX rule (the config's "time"; empty: not heard, UTC), and
  // whether the config is to be asked for again (localTime() used after it came).
  String tzName, tzRule;
  bool timeAsked = false, configResubscribe = false;
  // -- The network's ---------------------------------------------------------------------------
  bool metaSubscribed = false, viewerSubscribed = false;
  volatile bool viewer = false;
};
struct ExtrasHooks {
  void (*subscribe)();                                          // after the connection's others
  bool (*message)(const char *topic, const char *payload, size_t length);  // true: taken
  void (*network)(bool online);                                 // each network turn
  bool (*due)();                                                // a QoS 1 publish this turn
  void (*sketch)();                                             // each IoTAPS.run()
  void (*free)(Extras *extras);                                 // with the state (its destructor stays unlinked)
  void (*config)(const JsonDocument &config);                   // each retained .../config
};
const ExtrasHooks *extrasHooks = nullptr;
// IOTAPS_METADATA and the viewer's macros (set before setup() runs), and the calls that want the
// same (syncMetadata, setMetadata, viewerConnected).
bool extrasRegisteredMeta = false, extrasRegisteredViewer = false;
bool extrasUsedMeta = false, extrasUsedViewer = false;
bool wantMeta() { return extrasRegisteredMeta || extrasUsedMeta; }
bool wantViewer() { return extrasRegisteredViewer || extrasUsedViewer; }

struct State {
  IoTAPSConfig cfg;
  String compiledSsid, compiledPassword;
  Platform *plat = nullptr;
  Network *net = nullptr;
  Store *store = nullptr;
  Updater *updater = nullptr;
  Stream *console = nullptr;
  MqttSession *mqtt = nullptr;
  bool storeReady = false;
  bool started = false;
  bool background = false;  // the network runs in its own task
  bool trusted = false;
  bool hasConnection = false;
  bool savedConnection = false;
  P::Connection conn;  // set in begin(), read-only afterwards
  String statusTopic, commandTopic, otaTopic, setupTopic;
  unsigned long begunAt = 0;

  // -- Shared: the outbox, the inbox and the requests (under the lock) ---------------------
  JsonDocument metrics;     // key -> latest value not sent yet
  JsonDocument attributes;  // name -> text not sent yet
  bool attributesDue = false;
  P::Command *queued = nullptr;
  size_t queuedCount = 0;
  size_t queueSize = 0;
  uint8_t connectedEvents = 0, disconnectedEvents = 0;
  bool resetWanted = false;
  bool heldWanted = false;
  bool restartWanted = false;
  bool syncWanted = false;  // syncAll(): subscribe to the commands again (Library v1)
  volatile bool online = false;  // what connected() answers

  // -- The network's ------------------------------------------------------------------------
  String serialLine;
  bool consoleHold = false;
  unsigned long consoleHoldAt = 0;
  unsigned long lastReadyAt = 0;
  bool consoleBlinked = false;
  bool linked = false;
  bool held = false;
  unsigned long offlineSince = 0;
  unsigned long linkedAt = 0;
  unsigned long backoffMs = 1000;
  unsigned long nextAttemptAt = 0;
  bool networkStarted = false;
  bool networkReported = false;
  bool clockStarted = false;
  bool clockReported = false;
  bool clockStuckReported = false;
  unsigned long clockStartedAt = 0;
  unsigned long clockHttpAt = 0;
  bool clockHttpTried = false;
  time_t clockBase = 0;  // a clock handed over by the network or HTTP, when time() has none
  unsigned long clockBaseAt = 0;
  unsigned long lastDot = 0;
  bool otaRefused = false;
  unsigned long lastNudgeAt = 0;
  unsigned long linkTimeoutMs = 0;
  uint16_t heartbeatSeconds = 120;
  char bootId[13] = {0};
  unsigned long connectCount = 0;
  char session[24] = {0};
  unsigned long lastStatusAt = 0;
  unsigned long sequence = 0;
  unsigned long lastPublish = 0;
  bool everPublished = false;
  unsigned long lastBoardAt = 0;
  P::OtaOrder otaOrder;
  bool otaPending = false;
  String otaId, otaStatus;

  // -- The sketch's ---------------------------------------------------------------------------
  Handler handlers[MAX_HANDLERS];
  size_t handlerCount = 0;
  P::Command *dispatching = nullptr;  // the inbox's commands, taken out to run
  P::Command *remembered = nullptr;
  size_t rememberedCount = 0;
  size_t rememberSize = 0;
  String forgottenKeys;  // keys syncVirtual could not keep (logged once each)
  volatile bool boardLedOn = false;
  // Command values kept in flash.
  bool commandsDirty = false;
  unsigned long commandsSavedAt = 0;
  // "Send every" and "Send board health every" from IoTAPS (.../config); 0: none set.
  volatile unsigned long cloudEveryMs = 0;
  volatile unsigned long cloudHealthMs = 0;
  volatile bool urgent = false;     // the next envelope goes out at once
  bool inHandler = false;           // a command handler is running (its writes are urgent)
  bool configRefused = false;
  // System telemetry.
  volatile unsigned long runCalls = 0;  // IoTAPS.run() calls since the last board metrics
  unsigned long runCountAt = 0;
  unsigned long links = 0;              // connections to IoTAPS since boot
  unsigned long netSwitches = 0;        // moves between networks (MultiNetwork)
  MultiNetwork *multi = nullptr;        // the networks of IoTAPS.addNetwork(); made by the first
  unsigned long offlineTotalMs = 0;     // time without IoTAPS since boot, up to the last connect
  unsigned long bootCount = 0;          // 0: the board keeps no counters
  String lastSystemAttrs;               // the system attributes last sent, to send them on change
  // The platform's defaults (.../config "defaults"): the settings the sketch changed from
  // IoTAPSConfig's own values keep the sketch's (bits of SketchOwns); a new keepalive waits for
  // the next connection (0: none waiting).
  uint8_t sketchOwns = 0;
  uint16_t pendingKeepAlive = 0;
  // Wi-Fi setup: in setup, the hotspot (nullptr: USB only), when it began, the setup pin held
  // since.
  bool inSetup = false;
  SetupPortal *portal = nullptr;
  SetupPortal *ble = nullptr;  // Bluetooth LE setup, beside the hotspot
  unsigned long setupStartedAt = 0;
  unsigned long pinLowSince = 0;
  // Several Wi-Fi networks (1.0.2, WifiList.h): the ones Wi-Fi setup saved (read once), the
  // sketch's own (begin()'s first, then addWifi()'s), the networks to try, and the chooser that
  // joins one where there are several; when the network in use came up.
  WifiList savedWifi;
  bool wifiLoaded = false;
  WifiNetwork addedWifi[WIFI_SKETCH_MAX - 1];
  uint8_t addedWifiCount = 0;
  WifiNetwork sketchWifi[WIFI_SKETCH_MAX];
  uint8_t sketchWifiCount = 0;
  WifiCandidates wifiList;
  WifiChooser wifiChooser;
  bool wifiChoosing = false;
  unsigned long wifiUpAt = 0;
  // 1.0.2: the network a request is trying (tryFrom: where its answer goes; nullptr: none), and
  // the wrong setup codes in a row, the lock they set (lockedAt 0: none) and the next one's length.
  SetupPortal *tryFrom = nullptr;
  String trySsid, tryPassword;
  unsigned long tryStartedAt = 0;
  uint8_t codeFailures = 0;
  unsigned long lockedAt = 0, lockedFor = 0, nextLockMs = SETUP_LOCK_MS;
  // The hotspot after setup closed with a network from it (1.0.2): nullptr none; since when, and
  // whether the page has heard the board online.
  SetupPortal *lingering = nullptr;
  unsigned long lingerAt = 0;
  bool lingerOnline = false;
  // Wi-Fi recovery (Library v1): since when the Wi-Fi itself is down (0: up), the setup windows
  // in a row that closed without a new network, the Wi-Fi a saved one replaces (the sketch's or
  // the saved connection's), and the setup times the sketch chose before begin().
  unsigned long wifiDownSince = 0;
  uint8_t setupSkips = 0;
  bool skipLimitSaid = false;
  String baseSsid, basePassword;
  bool configTimeoutChosen = false, configSkipChosen = false;
  // Secret rotation: the fingerprint of the secret the board started with, the next
  // secret and its rotation ID, whether the next one failed on this connection, whether the
  // connection in progress uses it.
  String rotateTopic;
  // A Wi-Fi change from IoTAPS (1.0.2, WifiChange.h): its topic ("": none taken), the one on
  // trial, whether the board left IoTAPS for it yet, when it joined it, whether it goes back and
  // why, and the last one taken (QoS 1 may bring one twice).
  String wifiTopic;
  WifiChangeOrder change;
  String changePassword, changeReason, lastChangeId;
  bool changeOn = false, changeLeft = false, changeReverting = false;
  unsigned long changeAt = 0;
  String rotFrom, rotPending, rotId;
  bool rotPendingFailed = false;
  bool rotUsingPending = false;
  // Remote logs: lines waiting ("<level><source> text\n"), the library's line being
  // written, the level IoTAPS gives (-1: not said yet), the 20-a-second allowance.
  String logQueue;
  uint8_t logQueued = 0;
  String sayLine;
  uint8_t sayLineLevel = IOTAPS_LOG_INFO;
  bool dotLineOpen = false;
  int8_t cloudLogLevel = -1;
  float logTokens = 20;
  unsigned long logTokensAt = 0;
  // Readings kept offline: the ring, what the platform allows (-1: it has not said,
  // so it may not take measured_at), when the last kept one was sent.
  OfflineLog offline;
  long platformStoreKb = -1;
  unsigned long lastDrainAt = 0;
  unsigned long drained = 0;
  bool storingSaid = false;
  // The network task's last round, for the stuck-network watchdog, and whether the
  // watchdog has spoken for the stall in progress.
  volatile unsigned long netBeatAt = 0;
  volatile bool inOta = false;
  // The link the network reports down while connected (1.0.2): since when (0: up), and when it
  // was last asked.
  unsigned long linkDownSince = 0;
  unsigned long linkCheckedAt = 0;
  // TLS handshakes that failed for want of memory since the last connection (1.0.2).
  uint8_t tlsMemoryFailures = 0;
  // IoTAPS.delay() and the run() gap (1.0.2): inside a network step (a hook may wait), when
  // run() last served the network, and whether a long gap was said.
  bool inNetworkStep = false;
  unsigned long lastRunAt = 0;
  bool runGapSaid = false;
  // The breadcrumb (ResetRecord.h, 1.0.2): this boot's, whether the board keeps one, when it was
  // last written, and when the sketch last called IoTAPS.run() (written by the sketch, read by
  // the network's side, which alone writes the record).
  ResetRecord record = {};
  bool recordKept = false;
  unsigned long recordSavedAt = 0;
  volatile unsigned long runAtMs = 0;
  // The last restart, from the record the previous run left (lastResetKnown: it was valid).
  bool lastResetKnown = false;
  uint8_t lastResetStep = STEP_NONE, lastResetPlanned = PLANNED_NONE;
  unsigned long lastResetUptimeS = 0, lastResetHeap = 0;
  unsigned long lastResetRunS = 0;  // how long the last run had been up since IoTAPS.begin()
  // Resets by kind since the store was made (its stats), sent with the board metrics.
  unsigned long resetsWatchdog = 0, resetsPanic = 0, resetsBrownout = 0;
  // Crash restarts in a row before this start, each within CRASH_WINDOW_S of starting (1.0.2);
  // 0 again once this run passed it (startSettled).
  unsigned long crashLoop = 0;
  bool startSettled = false;
  // Bluetooth setup off for the firmware that runs (1.0.3): the board crashed while the
  // Bluetooth stack started, with this much memory free (bleOffNew: it was this start that found it).
  bool bleOff = false, bleOffNew = false;
  unsigned long bleOffHeap = 0;
  // A new firmware on trial (1.0.2): until it reached IoTAPS, with its version and the time the
  // network was up (the trial's clock). Then on probation until it ran CRASH_WINDOW_S once: a
  // crash loop before that goes back (crashedUpdate: found at this start).
  bool onTrial = false;
  String trialVersion;
  unsigned long trialNetMs = 0, trialTickAt = 0;
  bool probation = false;
  bool crashedUpdate = false;
  String crashedId, crashedVersion;
  // Memory below the floor (1.0.2): since when (0: not below), whether it was above earlier in
  // this run (only a fall shows a leak a restart heals), when it was last checked, and what was said.
  unsigned long lowMemorySince = 0, memoryCheckedAt = 0;
  bool memoryWasFine = false, lowMemorySaid = false;
  // The Wi-Fi's transmit power step after brownouts (0: the driver's own), whether the network
  // took it, and whether this start lowered it (1.0.2).
  uint8_t txStep = 0;
  bool txLimited = false, txLowered = false;
  bool txRestored = false;  // full power again from IoTAPS (P::WIFI_POWER_KEY) in this run
  // What the board trusts the broker with (Trust.h, 1.0.2); nullptr: not trusted yet.
  const char *trustKind = nullptr;
  // A trust bundle from IoTAPS (1.0.2). `trustUpdates`: this board takes them (the
  // platform's keys, an ESP32 TLS, a store that keeps one); `trustRefused`: the broker refused
  // P::TRUST_TOPIC (until the next start). The bundle kept (version 0: none), whether it is what
  // the TLS uses now, and certificate failures in a row with the trust in use (3 change to the
  // other one).
  bool trustUpdates = false, trustRefused = false;
  long bundleVersion = 0;
  char bundleExpires[11] = {0};
  String bundlePem;
  bool bundleInUse = false;
  uint8_t trustCertFailures = 0;
  // The bundle being received in this session (its manifest's figures), its PEM so far, which
  // slices came (bit i: slice i + 1), and whether its slices are subscribed. A manifest refused
  // once is not looked at again in this run.
  long pendingVersion = 0;
  size_t pendingSize = 0;
  uint8_t pendingParts = 0;
  char pendingSha[65] = {0};
  char pendingExpires[11] = {0};
  char *trustBuffer = nullptr;
  uint8_t trustGot = 0;
  bool trustPartsWanted = false, trustPartsSubscribed = false;
  long trustRefusedVersion = 0;
  // The hardware watchdog watches the network's side (1.0.2); a stuck network task already said.
  bool watching = false;
  bool stuckRestartDue = false;
  bool stuckSaid = false;
  // Groups (beginGroup/endGroup, Library v1): the one the sketch is writing, and the ones waiting
  // to go as "<epoch ms> <metrics JSON>" (shared, under the lock).
  bool grouping = false;
  unsigned long long groupAtMs = 0;
  JsonDocument groupDoc;
  String groups[MAX_GROUPS];
  // The sequence each group was first sent with, 0 until then: a group that was not acknowledged
  // goes again with the same message ID, so IoTAPS drops the copy when the first one arrived.
  unsigned long groupSequences[MAX_GROUPS] = {};
  uint8_t groupCount = 0;
  unsigned long lastGroupAt = 0;
  // Set by the first beginGroup(): a sketch without groups links none of their code.
  void (*groupStep)(bool online) = nullptr;
  // -- Library v1: the state, the status LED, the setup button and the serial console ---------
  volatile uint8_t netState = IOTAPS_STATE_IDLE;  // the network's view, read by the sketch
  uint8_t heardState = 0xFF;                      // what onStateChange last heard (the sketch's)
  std::function<void(IoTAPSState)> stateHandler;
  bool refused = false;  // IoTAPS refused the device key, until a connection works
  int led = -1;          // the status LED's pin (-1: none), or the first of three (RGB PWM)
  uint8_t ledKind = IOTAPS_LED_HIGH;
  int ledRgb[3] = {-1, -1, -1};
  bool ledPwm = false;
  unsigned long ledAt = 0;
  long ledShown = -1;  // the last colour and level written, so a pin is only written on change
  unsigned long identifyAt = 0, identifyFor = 0;  // Identify (1.0.2): the LED flashes white meanwhile
  int button = -1;
  bool buttonSeenUp = false, buttonDown = false, buttonRaw = false, buttonWarned = false, buttonCancelled = false;
  unsigned long buttonRawAt = 0, buttonDownAt = 0;
  bool forgetWanted = false;
  struct Command {
    const char *name;
    IoTAPSCommandHandler handler;
    const char *help;
  } commands[IoTAPSConsole::MAX_COMMANDS];
  uint8_t commandCount = 0;
  String consoleLine;  // a typed command waiting for the sketch's step (shared)
  bool consoleDue = false;
  String sketchSerialLine;  // boards without the USB setup read the serial port here
  JsonDocument written;     // the latest value of each key the sketch wrote (32 at most)
  // Events, properties, metadata, the viewer and the time zone, once the
  // sketch uses them.
  Extras *extras = nullptr;
  ~State() {
    if (extras != nullptr && extrasHooks != nullptr) extrasHooks->free(extras);
    delete[] queued;
    delete[] dispatching;
    delete[] remembered;
    delete mqtt;
    delete multi;
    free(trustBuffer);
  }
};

State *theState = nullptr;  // `state` is IoTAPSClass::state()

// Trust bundles from IoTAPS (1.0.2): only the ESP32's TLS takes them (Network::trustUpdates), and
// only a build with the platform's keys, which check them; elsewhere none of this is linked.
#if defined(IOTAPS_HOST_TEST)
const bool TAKES_TRUST_BUNDLES = true;  // the tests give the keys at run time
#elif defined(ESP32)
const bool TAKES_TRUST_BUNDLES = SIGNING_KEYS_COMPILED_IN;
#else
const bool TAKES_TRUST_BUNDLES = false;
#endif
// Wi-Fi setup over Bluetooth exists on the ESP32 family only (BlePortal.h); elsewhere the guard for
// its start (1.0.3) is not linked.
#if defined(ESP32) || defined(IOTAPS_HOST_TEST)
const bool BLUETOOTH_SETUP = true;
#else
const bool BLUETOOTH_SETUP = false;
#endif

State &S() {
  if (theState == nullptr) theState = new State();
  return *theState;
}

// The lock of the shared part; nothing while the platform has no tasks.
class Guard {
 public:
  Guard() : plat_(theState != nullptr ? theState->plat : nullptr) {
    if (plat_ != nullptr) plat_->lock();
  }
  ~Guard() {
    if (plat_ != nullptr) plat_->unlock();
  }

 private:
  Platform *plat_;
};

// -- Remote logs ---------------------------------------------------------------------------------

int8_t logLevel() {
  State &s = S();
  return s.cfg.remoteLogLevel >= 0 ? s.cfg.remoteLogLevel : s.cloudLogLevel;
}

// Queues one line; nothing when the level is off or below it. While IoTAPS has not said its
// level the line waits (16 at most) and is sent or dropped once it has.
void queueLog(uint8_t level, char source, const char *text, size_t length) {
  if (theState == nullptr) return;
  State &s = S();
  int8_t wanted = logLevel();
  if (wanted == 0 || (wanted > 0 && level > wanted) || length == 0) return;
  static const char LETTERS[] = "?EWID";
  Guard guard;
  if (s.logQueued >= 16) return;
  s.logQueue += LETTERS[level >= 1 && level <= 4 ? level : 3];
  s.logQueue += source;
  s.logQueue += ' ';
  for (size_t i = 0; i < length && i < 512; i++) s.logQueue += text[i];
  s.logQueue += '\n';
  s.logQueued++;
}

// The library's Serial messages, a line at a time ("#12 sent ..." lines are debug).
void sayRemote(uint8_t level, const char *text) {
  State &s = S();
  for (const char *c = text; *c; c++) {
    if (*c != '\n') {
      if (s.sayLine.length() == 0) s.sayLineLevel = level;
      if (s.sayLine.length() < 200 && *c != '\r') s.sayLine += *c;
      continue;
    }
    const char *line = s.sayLine.c_str();
    while (*line == '.' || *line == ' ') line++;
    if (*line) {
      uint8_t out = (s.sayLineLevel == IOTAPS_LOG_INFO && line[0] == '#') ? (uint8_t)IOTAPS_LOG_DEBUG : s.sayLineLevel;
      queueLog(out, 'L', line, strlen(line));
    }
    s.sayLine = "";
    s.sayLineLevel = IOTAPS_LOG_INFO;
  }
}

// The library's own text. On the ESP8266 the formats stay in flash (PSTR):
// string constants there would take RAM. A build with -DIOTAPS_NO_PRINT (PlatformIO build_flags,
// or arduino-cli --build-property compiler.cpp.extra_flags) has no text at all: smaller, and the
// library's own lines then reach neither the serial port nor the Logs tab.
#if !defined(IOTAPS_NO_PRINT)
void sayText(uint8_t level, const char *format, ...) {
  if (theState == nullptr) return;
  char line[256];
  va_list args;
  va_start(args, format);
#if defined(ESP8266)
  vsnprintf_P(line, sizeof(line), format, args);
#else
  vsnprintf(line, sizeof(line), format, args);
#endif
  va_end(args);
  bool isDot = line[0] == '.' && line[1] == '\0';
  bool isDone = strcmp(line, " done\n") == 0;
  bool closeDots;
  {
    // The sketch's task and the network task both print, and the open line is shared: without
    // the lock two lines at once came out garbled or not at all on the Logs tab (1.0.3).
    Guard guard;
    closeDots = theState->dotLineOpen && !isDot && !isDone && line[0] != '\n';
    bool remote = theState->started && theState->hasConnection;
    if (closeDots) {
      if (remote) sayRemote(theState->sayLineLevel, "\n");
      theState->dotLineOpen = false;
    }
    if (remote) sayRemote(level, line);
    size_t len = strlen(line);
    if (len > 0) theState->dotLineOpen = line[len - 1] != '\n';
  }
  if (theState->cfg.log) {
    if (closeDots) textOut().print("\n");
    textOut().print(line);
  }
}
#endif
#if defined(IOTAPS_NO_PRINT)
#define say(...) ((void)0)
#define sayDebug(...) ((void)0)
#define sayWarn(...) ((void)0)
#define sayError(...) ((void)0)
#elif defined(ESP8266)
#define say(format, ...) sayText(IOTAPS_LOG_INFO, PSTR(format), ##__VA_ARGS__)
#define sayDebug(format, ...) sayText(IOTAPS_LOG_DEBUG, PSTR(format), ##__VA_ARGS__)
#define sayWarn(format, ...) sayText(IOTAPS_LOG_WARN, PSTR(format), ##__VA_ARGS__)
#define sayError(format, ...) sayText(IOTAPS_LOG_ERROR, PSTR(format), ##__VA_ARGS__)
#else
#define say(format, ...) sayText(IOTAPS_LOG_INFO, format, ##__VA_ARGS__)
#define sayDebug(format, ...) sayText(IOTAPS_LOG_DEBUG, format, ##__VA_ARGS__)
#define sayWarn(format, ...) sayText(IOTAPS_LOG_WARN, format, ##__VA_ARGS__)
#define sayError(format, ...) sayText(IOTAPS_LOG_ERROR, format, ##__VA_ARGS__)
#endif
// Constant text printed directly (the console): in flash on the ESP8266 too.
#if defined(ESP8266)
#define TEXT(text) F(text)
#else
#define TEXT(text) text
#endif
void markStep(uint8_t step);
bool publishMessage(const char *topic, const char *payload, size_t length, bool retained, int qos) {
  State &s = S();
  if (defines.dump != nullptr) defines.dump(">", topic, payload, length);
  if (qos == 0 || !s.linked) return s.mqtt->publish(topic, payload, length, retained, qos);
  markStep(STEP_PUBLISH);  // waits for the broker's acknowledgement (1.0.2)
  bool sent = s.mqtt->publish(topic, payload, length, retained, qos);
  markStep(STEP_ONLINE);
  return sent;
}

// Online: up to 20 waiting lines in one QoS 0 message, at most 20 lines a second.
void flushLogs() {
  State &s = S();
  if (s.logQueued == 0 || !s.conn.topic.startsWith("v1/d/")) return;
  int8_t wanted = logLevel();
  if (wanted < 0) {
    if (millis() - s.linkedAt < 15000) return;  // its config comes first
    wanted = 0;  // a platform that does not take logs
  }
  unsigned long now = millis();
  s.logTokens += (float)(now - s.logTokensAt) * 0.02f;
  if (s.logTokens > 20) s.logTokens = 20;
  s.logTokensAt = now;
  if (wanted > 0 && s.logTokens < 1) return;
  String batch, rest;
  {
    Guard guard;
    batch = s.logQueue;
    s.logQueue = "";
    s.logQueued = 0;
  }
  String payload;
  int start = 0, taken = 0;
  while (start < (int)batch.length()) {
    int end = batch.indexOf('\n', start);
    if (end < 0) break;
    char letter = batch[start];
    uint8_t level = letter == 'E' ? 1 : letter == 'W' ? 2 : letter == 'I' ? 3 : 4;
    if (wanted > 0 && level <= wanted) {
      if (taken < (int)s.logTokens) {
        payload += batch.substring(start, end + 1);
        taken++;
      } else {
        rest += batch.substring(start, end + 1);  // waits for the next second
      }
    }
    start = end + 1;
  }
  s.logTokens -= taken;
  if (rest.length() > 0) {
    Guard guard;
    s.logQueue = rest + s.logQueue;
    for (unsigned i = 0; i < rest.length(); i++) {
      if (rest[i] == '\n') s.logQueued++;
    }
  }
  if (taken > 0) publishMessage(P::siblingTopic(s.conn.topic, "logs").c_str(), payload.c_str(), payload.length(), false, 0);
}

String pinKey(IoTAPSVirtualPin pin) { return String("V") + String((int)pin); }

// A time for "since" fields that use 0 for "not now": never 0, and never later than `now` (a
// plain `now | 1` is one millisecond ahead half the time, and `millis() - since` then wraps).
unsigned long stamp(unsigned long now) { return (now - 1) | 1; }
bool hasText(const char *value) { return value != nullptr && value[0] != '\0'; }
// The sketch carries its connection: a device ID or explicit broker credentials.
bool compiledIn() { return hasText(S().cfg.deviceId) || hasText(S().cfg.clientId); }

// -- The breadcrumb (1.0.2) ---------------------------------------------------------------------
// Only the network's side writes it: at each step, and once a second (uptime, heap).

void saveRecord() {
  State &s = S();
  if (!s.recordKept) return;
  unsigned long now = millis();
  s.record.uptimeS = now / 1000;
  unsigned long ranAt = s.runAtMs;
  s.record.runAtS = ranAt == 0 ? 0 : (ranAt / 1000 > 0 ? ranAt / 1000 : 1);
  long heap = s.plat->freeHeap(), block = s.plat->largestBlock();
  s.record.freeHeap = heap > 0 ? (uint32_t)heap : 0;
  s.record.largestBlock = block > 0 ? (uint32_t)block : 0;
  s.record.background = s.background ? 1 : 0;
  resetSeal(s.record);
  s.plat->saveResetRecord(s.record);
  s.recordSavedAt = now;
}

// The network's side is alive (1.0.2): from every network turn, every step, between the
// subscriptions and in an update's download, so no wait between two comes near the watchdog.
void petWatchdog() {
  State &s = S();
  if (s.watching) s.plat->feedWatchdog();
}

void markStep(uint8_t step) {
  State &s = S();
  petWatchdog();
  if (s.record.step == step) return;
  s.record.step = step;
  saveRecord();
}

void tickRecord() {
  State &s = S();
  if (s.recordKept && millis() - s.recordSavedAt >= 1000) saveRecord();
}

// The chip's reason for its last start, in the words the platforms use (Esp.cpp, Pico.cpp,
// ArduinoWifi.cpp): a watchdog, a crash, or the power.
enum ResetKind : uint8_t { RESET_OTHER, RESET_WATCHDOG, RESET_PANIC, RESET_BROWNOUT };
ResetKind resetKind(const String &reason) {
  String text = reason;
  text.toLowerCase();
  if (text.indexOf("watchdog") >= 0 || text.indexOf("wdt") >= 0) return RESET_WATCHDOG;
  if (text.indexOf("exception") >= 0 || text.indexOf("panic") >= 0 || text.indexOf("lockup") >= 0) return RESET_PANIC;
  if (text.indexOf("brownout") >= 0 || text.indexOf("glitch") >= 0) return RESET_BROWNOUT;
  return RESET_OTHER;
}

// At begin(): what the previous run left (a power cut leaves nothing valid), then a fresh record.
void readLastReset() {
  State &s = S();
  s.recordKept = s.plat->keepsResetRecord();
  if (!s.recordKept) return;
  ResetRecord last;
  memset(&last, 0, sizeof(last));
  s.plat->loadResetRecord(last);
  if (!resetValid(last)) return;
  s.lastResetKnown = true;
  s.lastResetStep = resetCulprit(last);
  s.lastResetPlanned = last.planned;
  s.lastResetUptimeS = last.uptimeS;
  s.lastResetHeap = last.freeHeap;
  s.lastResetRunS = last.uptimeS >= last.begunAtS ? last.uptimeS - last.begunAtS : 0;
}

void startRecord() {
  State &s = S();
  if (!s.recordKept) return;
  memset(&s.record, 0, sizeof(s.record));
  s.record.step = STEP_START;
  s.record.begunAtS = millis() / 1000;
  saveRecord();
}

// Before the library restarts the board: `planned` says why in the breadcrumb, so the next start
// knows the library asked for it, and the serial port is emptied (1.0.2).
void beforeRestart(uint8_t planned) {
  State &s = S();
  if (s.recordKept) {
    s.record.planned = planned;
    saveRecord();
  }
  Serial.flush();
  delay(200);
}

void restartNow(uint8_t planned) {
  beforeRestart(planned);
  S().plat->restart();
}

// The store's counters (Store::loadStats), as JSON.
bool readStats(JsonDocument &stats) {
  State &s = S();
  String json;
  if (!s.storeReady || !s.store->loadStats(json)) return false;
  return deserializeJson(stats, json.c_str(), json.length()) == DeserializationError::Ok;
}

bool writeStats(const JsonDocument &stats) {
  State &s = S();
  if (!s.storeReady) return false;
  String json;
  serializeJson(stats, json);
  return s.store->saveStats(json);
}

// Brownout restarts in a row, each within CRASH_WINDOW_S of starting (or of unknown length: a
// brownout may clear RTC memory), lower the Wi-Fi's transmit power one step (1.0.2). The step is
// kept in the store and given to the network, which applies it from its next join.
void countBrownouts(JsonDocument &stats, ResetKind kind) {
  State &s = S();
  bool soon = !s.lastResetKnown || s.lastResetRunS < CRASH_WINDOW_S;
  unsigned long brownouts = s.lastResetPlanned == PLANNED_NONE && kind == RESET_BROWNOUT && soon
                                ? (stats["brownouts"] | 0UL) + 1
                                : 0;
  uint8_t step = stats["tx_step"] | 0;
  if (step > TX_STEPS) step = TX_STEPS;
  if (brownouts >= BROWNOUTS_TO_LOWER && step < TX_STEPS && s.net->limitTxPower(TX_STEPS_DBM[step])) {
    step++;
    brownouts = 0;
    s.txLowered = true;
    stats["tx_step"] = step;
  }
  if (brownouts > 0) {
    stats["brownouts"] = brownouts;
  } else {
    stats.remove("brownouts");
  }
  s.txStep = step;
  s.txLimited = step > 0 && s.net->limitTxPower(TX_STEPS_DBM[step - 1]);
}

// What the board trusts the broker with (1.0.2, Trust.h): what the network made of the roots, or
// the roots as given. Said once on Serial, and sent as tls_trust and tls_trust_expires.
void sayTrust() {
  State &s = S();
  if (TAKES_TRUST_BUNDLES && s.bundleInUse) {
    s.trustKind = TRUST_BUNDLE;
    say("TLS trust: bundle %ld from IoTAPS, valid until %s\n", s.bundleVersion, s.bundleExpires);
    return;
  }
  const char *kind = s.net->trustKind();
  s.trustKind = kind != nullptr ? kind : trustKindOf(s.conn.caPem.c_str());
  if (strcmp(s.trustKind, TRUST_LE_YR) == 0) {
    say("TLS trust: Let's Encrypt YR1, YR2 and YR3, valid until 2028-09-02\n");
  } else if (strcmp(s.trustKind, TRUST_ISRG) == 0) {
    say("TLS trust: ISRG Root X1 and X2, valid until 2035-06-04\n");
  } else {
    say("TLS trust: the root certificates given\n");
  }
  if (s.cfg.tlsTrust == IOTAPS_TRUST_ROOTS && strcmp(s.trustKind, TRUST_ISRG) != 0) {
    sayWarn("tlsTrust = IOTAPS_TRUST_ROOTS needs ISRG Root X1 in the roots (rootCa, or set the board up over USB)\n");
  }
}

// The console's "Restore full power" (1.0.2, P::WIFI_POWER_KEY): someone fixed the supply. The step
// and the brownout count are forgotten, the Wi-Fi sends at full power from now on, and
// wifi_tx_power says 0 until the next start. Brownouts in a row lower it again.
void restoreTxPower() {
  State &s = S();
  if (s.txStep == 0) return;
  JsonDocument stats;
  readStats(stats);
  stats.remove("tx_step");
  stats.remove("brownouts");
  writeStats(stats);
  s.txStep = 0;
  s.txLimited = false;
  s.txRestored = s.net->limitTxPower(FULL_TX_DBM);
  say("The Wi-Fi sends at full power again (asked from IoTAPS)\n");
  Guard guard;
  s.attributesDue = true;
}

// At begin(), in the store's counters: one more boot, the unplanned restarts by kind, and the
// crash loop (1.0.2): the last run ended in a watchdog or a crash within CRASH_WINDOW_S of
// starting (the breadcrumb says when; a power cut leaves none, and ends the loop). An update on
// probation that crash-loops is found here (crashedUpdate), once.
void countStart() {
  State &s = S();
  if (!s.storeReady) return;
  JsonDocument stats;
  readStats(stats);
  s.bootCount = (stats["boots"] | 0UL) + 1;
  stats["boots"] = s.bootCount;
  ResetKind kind = resetKind(s.plat->resetReason());
  const char *counter = nullptr;
  if (s.lastResetPlanned != PLANNED_NONE) {
    counter = "resets_planned";
  } else {
    switch (kind) {
      case RESET_WATCHDOG: counter = "resets_watchdog"; break;
      case RESET_PANIC: counter = "resets_panic"; break;
      case RESET_BROWNOUT: counter = "resets_brownout"; break;
      default: break;
    }
  }
  if (counter != nullptr) stats[counter] = (stats[counter] | 0UL) + 1;
  s.resetsWatchdog = stats["resets_watchdog"] | 0UL;
  s.resetsPanic = stats["resets_panic"] | 0UL;
  s.resetsBrownout = stats["resets_brownout"] | 0UL;
  bool crashed = s.lastResetKnown && s.lastResetPlanned == PLANNED_NONE && s.lastResetRunS < CRASH_WINDOW_S &&
                 (kind == RESET_WATCHDOG || kind == RESET_PANIC);
  s.crashLoop = crashed ? (stats["crash_loop"] | 0UL) + 1 : 0;
  if (s.crashLoop > 0) {
    stats["crash_loop"] = s.crashLoop;
  } else {
    stats.remove("crash_loop");
  }
  // The board restarted on its own while the Bluetooth stack started (1.0.3: on the classic ESP32
  // Bluedroid's memory ran out beside the hotspot, at every start). Bluetooth stays off while this
  // firmware runs, so setup opens with the hotspot and USB instead of crashing again; another
  // firmware tries it again.
  if (BLUETOOTH_SETUP) {
    String firmwareId = s.updater != nullptr ? s.updater->imageId() : String();
    if (firmwareId.length() == 0) firmwareId = s.cfg.firmware;
    if (s.lastResetKnown && s.lastResetPlanned == PLANNED_NONE && s.lastResetStep == STEP_BLUETOOTH && kind != RESET_OTHER) {
      stats["ble_off"] = firmwareId;
      stats["ble_off_heap"] = s.lastResetHeap;
      s.bleOffNew = true;
    }
    s.bleOff = !stats["ble_off"].isNull() && firmwareId == (stats["ble_off"] | "");
    if (s.bleOff) {
      s.bleOffHeap = stats["ble_off_heap"] | 0UL;
    } else {
      stats.remove("ble_off");
      stats.remove("ble_off_heap");
    }
  }
  countBrownouts(stats, kind);
  JsonObjectConst probation = stats["probation"].as<JsonObjectConst>();
  s.probation = !probation.isNull();
  String image = s.updater != nullptr ? s.updater->imageId() : String();
  if (s.probation && image.length() > 0 && image != (probation["image"] | "")) {
    // Another image runs now (a USB upload, another updater): the probation was the last one's.
    s.probation = false;
    stats.remove("probation");
  }
  if (s.probation && s.crashLoop >= CRASH_LOOP) {
    s.crashedUpdate = true;
    s.crashedId = probation["id"] | "";
    s.crashedVersion = probation["version"] | "";
    s.probation = false;
    stats.remove("probation");  // one try: a board that cannot go back reports the loop
  }
  if (!writeStats(stats)) s.bootCount = 0;
}

// What the outcome of an update calls the new firmware: its version, or "the new firmware".
String newFirmware(const String &version) {
  return version.length() > 0 ? version : String(IOTAPS_FLASH_TEXT("the new firmware"));
}
// The outcome the previous firmware reports after going back (1.0.2): "failed: rolled back: <why>".
String rolledBackOutcome(const String &why) {
  String outcome = IOTAPS_FLASH_TEXT("failed: rolled back: ");
  outcome += why;
  return outcome;
}

// An update that crash-loops before it ran CRASH_WINDOW_S once (1.0.2): back to the previous
// firmware where the board can (ESP32), which reports why; elsewhere the loop is only reported
// (crash_loop).
void leaveCrashedUpdate() {
  State &s = S();
  if (!s.crashedUpdate || s.updater == nullptr) return;
  String why = newFirmware(s.crashedVersion);
  why += IOTAPS_FLASH_TEXT(" crashed ");
  why += String(s.crashLoop);
  why += IOTAPS_FLASH_TEXT(" times in a row within ");
  why += String(CRASH_WINDOW_S / 60);
  why += IOTAPS_FLASH_TEXT(" min of starting");
  sayWarn("%s: going back to the previous firmware\n", why.c_str());
  s.store->saveOtaOutcome(s.crashedId, rolledBackOutcome(why));
  beforeRestart(PLANNED_ROLLBACK);
  if (s.updater->rollBack()) return;  // restarts into the previous firmware: not reached on a board
  String id, status;
  s.store->takeOtaOutcome(id, status);
  sayWarn("This board cannot go back to the previous firmware: the crash loop is reported (crash_loop)\n");
  s.record.planned = PLANNED_NONE;
  saveRecord();
}

// -- The clock ----------------------------------------------------------------------------

time_t currentTime() {
  time_t now = time(nullptr);
  if (now >= P::CLOCK_VALID_AFTER) return now;
  State &s = S();
  if (s.clockBase >= P::CLOCK_VALID_AFTER) return s.clockBase + (time_t)((millis() - s.clockBaseAt) / 1000);
  return now;
}

void setCurrentTime(time_t value) {
  State &s = S();
  s.clockBase = value;
  s.clockBaseAt = millis();
#if defined(ESP32) || defined(ESP8266) || defined(ARDUINO_ARCH_RP2040) || defined(IOTAPS_HAS_SETTIMEOFDAY)
  struct timeval now = {value, 0};
  settimeofday(&now, nullptr);  // the TLS stack reads time() to check the certificate
#elif defined(ARDUINO_ARCH_MBED)
  set_time(value);  // mbed TLS checks the certificate against the RTC
#endif
}

// -- Status messages ---------------------------------------------------------------------

void dropTrustPending();
void nextSession() {
  State &s = S();
  s.connectCount++;
  snprintf(s.session, sizeof(s.session), "%s-%lu", s.bootId, s.connectCount);
  // A bundle half received in the last session starts again from its retained manifest.
  s.trustPartsSubscribed = false;
  if (TAKES_TRUST_BUNDLES && (s.trustBuffer != nullptr || s.trustPartsWanted)) dropTrustPending();
}

bool publishStatus(bool online, int qos, const char *reason = nullptr) {
  State &s = S();
  char status[P::STATUS_BUFFER];
  P::statusPayload(status, sizeof(status), online, s.session, s.heartbeatSeconds, reason);
  return publishMessage(s.statusTopic.c_str(), status, strlen(status), false, qos);
}

// The broker sends no will after a clean DISCONNECT, so every clean disconnect (an update,
// the console's hold, a restart) says "offline" for this session first, and why (1.0.2: the
// console shows "Restarting" or "Updating", and offline alerts wait; P::REASON_*).
void disconnectCleanly(const char *reason) {
  State &s = S();
  if (s.mqtt == nullptr || !s.mqtt->connected()) return;
  publishStatus(false, 1, reason);
  s.mqtt->disconnect();
}

void setLed(bool on) {
  State &s = S();
  if (s.cfg.ledPin < 0) return;
  digitalWrite(s.cfg.ledPin, (on != s.cfg.ledActiveLow) ? HIGH : LOW);
}

void onBoardLed(const IoTAPSParam &param) {
  S().boardLedOn = param.asBool();
  setLed(S().boardLedOn);
}

bool rotates();

String features() {
  State &s = S();
  String out;
  if (s.console != nullptr && s.storeReady) out = "usb-setup";
  if (s.updater != nullptr && !s.otaRefused) {
    if (out.length() > 0) out += ",";
    out += "ota";
  } else if (s.updater == nullptr) {
    // A capability, not a refusal: this board cannot update over the air.
    if (out.length() > 0) out += ",";
    out += "no-ota";
  }
  if (s.offline.available()) out += out.length() > 0 ? ",store" : "store";  // readings kept offline
  if (signingKeysBuiltIn()) out += out.length() > 0 ? ",signed" : "signed";  // updates must be signed
  if (s.net != nullptr && s.net->needsSsid() && s.storeReady && (s.plat->setupPortal() != nullptr || s.console != nullptr)) {
    out += out.length() > 0 ? ",wifi-setup" : "wifi-setup";  // Wi-Fi set up without code
  }
  if (s.net != nullptr && s.net->needsSsid() && s.storeReady && s.plat->setupPortal() != nullptr) {
    // 1.0.2: the hotspot page itself (<IoTAPSWifiSetup.h>), WPA2 with the password the Connect tab
    // shows; wifi-setup alone also means setup over USB.
    out += out.length() > 0 ? ",softap-setup" : "softap-setup";
  }
  if (s.net != nullptr && s.net->needsSsid() && s.storeReady && s.plat->bleSetupPortal() != nullptr && !s.bleOff) {
    out += out.length() > 0 ? ",ble-setup" : "ble-setup";  // ... and over Bluetooth LE (not once it crashed, 1.0.3)
  }
  if (rotates()) out += out.length() > 0 ? ",rotate" : "rotate";  // takes a new secret without flashing
  if (s.wifiTopic.length() > 0) out += out.length() > 0 ? ",wifi-remote" : "wifi-remote";  // 1.0.2: Wi-Fi changes from IoTAPS
  if (TAKES_TRUST_BUNDLES && s.trustUpdates && !s.trustRefused) {
    out += out.length() > 0 ? ",trust-update" : "trust-update";  // 1.0.2: takes trust bundles
  }
  return out;
}

// -- Wi-Fi setup without code --------------------------------------------------------------------

bool needsWifi() {
  State &s = S();
  return s.net != nullptr && s.net->needsSsid() && s.conn.wifiSsid.length() == 0;
}

// The code the setup page asks for: from the secret, so IoTAPS shows the same on the Connect tab
// (SetupCode.h).
String setupCode() {
  char out[SETUP_CODE_LENGTH + 1];
  setupCodeOf(S().conn.password.c_str(), out);
  return out;
}

// Whether a code typed on the hotspot's page or sent over Bluetooth opens setup (1.0.2): this
// board's, for the secret it uses or for the one IoTAPS is rotating it to (IoTAPS may show that
// one already), compared in constant time and both always, so the time says neither which nor how
// close.
bool setupCodeAccepted(const String &code) {
  State &s = S();
  char expected[SETUP_CODE_LENGTH + 1];
  setupCodeOf(s.conn.password.c_str(), expected);
  bool accepted = sameSetupCode(code.c_str(), expected);
  if (s.rotPending.length() > 0) {
    setupCodeOf(s.rotPending.c_str(), expected);
    accepted = sameSetupCode(code.c_str(), expected) || accepted;
  }
  return accepted;
}

String fingerprint(const String &secret);

// The saved networks record the sketch's Wi-Fi they were made over ("over"): they are used while
// the board still starts with that Wi-Fi (the sketch's, or the saved connection's), so a network
// sent from a phone or over USB goes before the sketch's own, and flashing a different Wi-Fi starts
// over. With one network this is 1.0.1's fingerprint, so its saved network stays after an update.
String sketchWifiFingerprint() {
  State &s = S();
  String text;
  for (uint8_t i = 0; i < s.sketchWifiCount; i++) {
    if (i > 0) text += '\n';
    text += s.sketchWifi[i].ssid + "\n" + s.sketchWifi[i].password;
  }
  return fingerprint(text);
}

// The networks to try again: saved first, then the sketch's; several go to the chooser (1.0.2).
// The network in use stays the one named while it is still among them.
void refreshWifiList() {
  State &s = S();
  if (s.net == nullptr || !s.net->needsSsid()) return;
  wifiCandidates(s.savedWifi, s.sketchWifi, s.sketchWifiCount, s.wifiList);
  // Not where several kinds of network take turns (MultiNetwork): its own failover runs those.
  s.wifiChoosing = s.wifiList.count > 1 && !(s.multi != nullptr && s.net == s.multi);
  int8_t at = s.wifiList.find(s.conn.wifiSsid);
  if (at < 0) at = s.wifiList.count > 0 ? 0 : -1;
  s.conn.wifiSsid = at >= 0 ? s.wifiList.at[at]->ssid : String();
  s.conn.wifiPassword = at >= 0 ? s.wifiList.at[at]->password : String();
}

void loadSavedWifi() {
  State &s = S();
  if (s.wifiLoaded) return;
  s.wifiLoaded = true;
  s.baseSsid = s.conn.wifiSsid;
  s.basePassword = s.conn.wifiPassword;
  if (s.net == nullptr || !s.net->needsSsid()) return;
  // The sketch's networks: begin()'s (or the saved connection's), then addWifi()'s, each name once.
  s.sketchWifiCount = 0;
  if (s.baseSsid.length() > 0) s.sketchWifi[s.sketchWifiCount++] = {s.baseSsid, s.basePassword};
  for (uint8_t i = 0; i < s.addedWifiCount && s.sketchWifiCount < WIFI_SKETCH_MAX; i++) {
    if (s.addedWifi[i].ssid != s.baseSsid) s.sketchWifi[s.sketchWifiCount++] = s.addedWifi[i];
  }
  String json;
  JsonDocument doc;
  WifiList record;
  if (s.storeReady && s.store->loadWifi(json) && deserializeJson(doc, json.c_str(), json.length()) == DeserializationError::Ok &&
      record.read(doc.as<JsonVariantConst>()) && (s.sketchWifiCount == 0 || record.over == sketchWifiFingerprint())) {
    s.savedWifi = record;
  }
  s.conn.wifiSsid = "";  // the first network to try
  refreshWifiList();
}

// The saved networks into the store; the record goes when there is nothing to keep.
bool saveSavedWifi() {
  State &s = S();
  if (!s.storeReady) return false;
  s.savedWifi.over = s.sketchWifiCount > 0 ? sketchWifiFingerprint() : String();
  JsonDocument doc;
  String json;
  if (s.savedWifi.write(doc)) serializeJson(doc, json);
  return s.store->saveWifi(json);
}

// A network from Wi-Fi setup (the page, Bluetooth, USB) goes first among the saved ones (1.0.2:
// at most WIFI_SAVED_MAX, the oldest goes); "" forgets them all (the console's connection brings
// its own Wi-Fi).
bool saveWifi(const String &ssid, const String &password) {
  State &s = S();
  if (!s.storeReady) return false;
  loadSavedWifi();
  if (ssid.length() == 0) {
    s.savedWifi.clear();
    s.savedWifi.aside = false;
  } else if (!s.savedWifi.add(ssid, password)) {
    return false;
  }
  bool saved = saveSavedWifi();
  refreshWifiList();
  return saved;
}

void joinNetwork(const String &ssid, const String &password) {
  State &s = S();
  s.net->configure(ssid.c_str(), password.c_str());
  s.net->setTimeouts(s.cfg.tcpTimeoutMs, s.cfg.tlsHandshakeSeconds);
  s.net->begin();
}

// One network is joined as before; several go to the chooser, which starts with the one the
// board last reached IoTAPS over (at the next step).
void startNetwork() {
  State &s = S();
  if (s.wifiChoosing) {
    s.wifiChooser.restart();
    return;
  }
  joinNetwork(s.conn.wifiSsid, s.conn.wifiPassword);
}

// The board's network as the chooser drives it; no scans while setup is open (its page and
// Bluetooth scan for their lists).
class ChooserRadio : public WifiRadio {
 public:
  void join(const WifiNetwork &network) override {
    say("\nWi-Fi: trying \"%s\"", network.ssid.c_str());
    joinNetwork(network.ssid, network.password);
  }
  bool up(unsigned long now) override { return S().net->step(now); }
  JoinProblem problem(bool &settled) override { return S().net->joinProblem(settled); }
  void idle() override { S().net->reset(); }
  ScanDriver *scanner() override { return S().inSetup ? nullptr : S().net->scanner(); }
  void scanned(uint8_t inReach, uint8_t count) override {
    say("\nWi-Fi: %u of the %u networks in reach", (unsigned)inReach, (unsigned)count);
  }
};

// The network's step: with several Wi-Fi networks, the chooser's (1.0.2).
bool wifiStep(unsigned long now) {
  State &s = S();
  if (!s.wifiChoosing) return s.net->step(now);
  ChooserRadio radio;
  bool up = s.wifiChooser.step(radio, s.wifiList, now);
  if (s.wifiChooser.takeJoined()) {
    const WifiNetwork *network = s.wifiList.at[s.wifiChooser.current()];
    s.conn.wifiSsid = network->ssid;
    s.conn.wifiPassword = network->password;
  }
  return up;
}

// IoTAPS reached: the saved network in use goes first, for the next start (1.0.2).
void noteWifiWorked() {
  State &s = S();
  if (!s.wifiChoosing || !s.savedWifi.promote(s.conn.wifiSsid)) return;
  saveSavedWifi();
  refreshWifiList();
  s.wifiChooser.upOn(s.wifiList.find(s.conn.wifiSsid));
}

void endLinger();

void startSetup() {
  State &s = S();
  if (s.inSetup) return;
  endLinger();  // the same hotspot opens again
  s.inSetup = true;
  s.setupStartedAt = millis();
  s.portal = s.plat->setupPortal();
  String hotspot = String("IoTAPS-") + s.conn.username;
  if (hotspot.length() > 32) hotspot = hotspot.substring(0, 32);
  // The hotspot's password comes from the secret IoTAPS shows codes for: the next one once the
  // board holds it (IoTAPS switches to it as soon as the board confirmed), else its own (1.0.2).
  char password[HOTSPOT_PASSWORD_LENGTH + 1];
  hotspotPasswordOf(s.rotPending.length() > 0 ? s.rotPending.c_str() : s.conn.password.c_str(), password);
  // The sealed Bluetooth session takes the setup key of either secret, as the codes are (1.0.2).
  uint8_t key[SETUP_KEY_LENGTH], next[SETUP_KEY_LENGTH];
  setupKeyOf(s.conn.password.c_str(), key);
  bool rotating = s.rotPending.length() > 0;
  if (rotating) setupKeyOf(s.rotPending.c_str(), next);
  SetupInfo info = {hotspot.c_str(), s.conn.username.c_str(), s.conn.name.c_str(), s.plat->chip(), s.cfg.firmware, IOTAPS_VERSION, password,
                    s.conn.wifiSsid.c_str(), s.led >= 0, key, rotating ? next : nullptr};
  if (s.portal != nullptr && !s.portal->begin(info)) s.portal = nullptr;
  s.ble = (s.bleOff || !BLUETOOTH_SETUP) ? nullptr : s.plat->bleSetupPortal();
  if (s.ble != nullptr) {
    // A crash inside the Bluetooth stack's start is known by this step at the next start
    // (countStart, 1.0.3), with the memory free just before it.
    markStep(STEP_BLUETOOTH);
    bool started = s.ble->begin(info);
    markStep(STEP_SETUP);
    if (!started) {
      sayWarn("\nWi-Fi setup over Bluetooth did not start (%ld KB free)\n", s.plat->freeHeap() / 1024);
      s.ble = nullptr;
    }
  }
  volatile uint8_t *keys[2] = {key, next};  // the portals keep their own copies
  for (volatile uint8_t *k : keys) {
    for (size_t i = 0; i < SETUP_KEY_LENGTH; i++) k[i] = 0;
  }
  if (s.portal != nullptr) {
    say("\nWi-Fi setup: join the Wi-Fi \"%s\" (password %s): its page opens by itself, or open http://192.168.4.1 "
        "(setup code %s); or send the Wi-Fi from the device's Connect tab over USB\n",
        hotspot.c_str(), password, setupCode().c_str());
  } else if (s.ble == nullptr) {
    say("\nWi-Fi setup: send the Wi-Fi from the device's Connect tab over USB\n");
  }
  if (s.ble != nullptr) {
    say("Wi-Fi setup over Bluetooth: \"%s\", from the device's Connect tab in Chrome (setup code %s)\n",
        hotspot.c_str(), setupCode().c_str());
  } else if (BLUETOOTH_SETUP && s.bleOff && s.plat->bleSetupPortal() != nullptr) {
    sayWarn("Wi-Fi setup over Bluetooth is off for this firmware: the board restarted while Bluetooth started "
            "(%lu KB free)\n",
            s.bleOffHeap / 1024);
  }
}

// `keepHotspot`: the hotspot stays a little for its page (endLinger closes it).
void endSetup(bool keepHotspot = false) {
  State &s = S();
  if (s.portal != nullptr && keepHotspot) {
    s.lingering = s.portal;
    s.lingerAt = millis();
    s.lingerOnline = false;
  } else if (s.portal != nullptr) {
    s.portal->end();
  }
  if (s.ble != nullptr) s.ble->end();  // frees the Bluetooth stack's memory
  s.portal = nullptr;
  s.ble = nullptr;
  s.inSetup = false;
  // The next window starts over: no network on trial, no wrong codes counted, no lock (1.0.2).
  s.tryFrom = nullptr;
  s.trySsid = "";
  s.tryPassword = "";
  s.codeFailures = 0;
  s.lockedAt = 0;
  s.nextLockMs = SETUP_LOCK_MS;
}

SetupAnswer setupAnswer(SetupState state, const char *ssid = "", unsigned long waitS = 0, const char *ip = "") {
  SetupAnswer answer;
  answer.state = state;
  answer.message = "";
  answer.ssid = ssid;
  answer.waitS = waitS;
  answer.ip = ip;
  return answer;
}

// The answer to a request from the page or Bluetooth (1.0.2): its state and what goes with it,
// and a line for the person formatted like say() (on the ESP8266 the format stays in flash).
// Not log text: a build without print still answers.
void answerText(SetupPortal *to, SetupAnswer answer, const char *format, ...) {
  char text[176];
  va_list args;
  va_start(args, format);
#if defined(ESP8266)
  vsnprintf_P(text, sizeof(text), format, args);
#else
  vsnprintf(text, sizeof(text), format, args);
#endif
  va_end(args);
  answer.message = text;
  to->answer(answer);
}
#if defined(ESP8266)
#define answerSetup(to, answer, format, ...) answerText(to, answer, PSTR(format), ##__VA_ARGS__)
#else
#define answerSetup(to, answer, format, ...) answerText(to, answer, format, ##__VA_ARGS__)
#endif

// Whether wrong setup codes have locked setup (1.0.2); `waitS`: the seconds left.
bool setupLocked(unsigned long now, unsigned long &waitS) {
  State &s = S();
  if (s.lockedAt == 0) return false;
  unsigned long gone = now - s.lockedAt;
  if (gone >= s.lockedFor) {
    s.lockedAt = 0;
    return false;
  }
  waitS = (s.lockedFor - gone + 999) / 1000;
  return true;
}

void answerLocked(SetupPortal *to, unsigned long waitS) {
  answerSetup(to, setupAnswer(SetupState::Locked, "", waitS), "Too many wrong setup codes: try again in %lu s.", waitS);
}

// A wrong setup code (1.0.2): the hotspot and Bluetooth count together, and a run of
// SETUP_CODE_TRIES locks setup, each lock twice the last.
void wrongSetupCode(SetupPortal *from, unsigned long now) {
  State &s = S();
  if (++s.codeFailures < SETUP_CODE_TRIES) {
    answerSetup(from, setupAnswer(SetupState::WrongCode), "That setup code is not this board's.");
    return;
  }
  s.codeFailures = 0;
  s.lockedAt = stamp(now);
  s.lockedFor = s.nextLockMs;
  s.nextLockMs = s.nextLockMs >= SETUP_LOCK_MAX_MS / 2 ? SETUP_LOCK_MAX_MS : s.nextLockMs * 2;
  sayWarn("Wi-Fi setup: %u wrong setup codes in a row, none checked for %lu s\n", (unsigned)SETUP_CODE_TRIES,
          s.lockedFor / 1000);
  answerLocked(from, s.lockedFor / 1000);
}

// The network becomes the board's: saved, and setup closed. `joined`: the board is on it already
// (tried first); otherwise it joins it now.
void keepSetupNetwork(SetupPortal *from, const String &ssid, const String &password, bool joined) {
  State &s = S();
  s.conn.wifiSsid = ssid;  // the network in use, first among the saved ones (1.0.2)
  s.conn.wifiPassword = password;
  saveWifi(ssid, password);
  if (joined) {
    String ip = s.net->ip();
    answerSetup(from, setupAnswer(SetupState::Saved, ssid.c_str(), 0, ip.c_str()),
                "Saved: the board joined \"%s\" and connects to IoTAPS now. You may close this page.", ssid.c_str());
    say("\nWi-Fi \"%s\" joined and saved\n", ssid.c_str());
    if (from == s.portal) say("The hotspot stays until the board reached IoTAPS, for its page\n");
  } else {
    answerSetup(from, setupAnswer(SetupState::Saved, ssid.c_str()), "Saved: the board joins \"%s\" now. You may close this page.",
                ssid.c_str());
    say("Wi-Fi \"%s\" saved\n", ssid.c_str());
  }
  endSetup(joined && from == s.portal);  // the page that sent it shows the board online
  s.setupSkips = 0;
  s.skipLimitSaid = false;
  s.offlineSince = millis();
  if (joined) {
    s.wifiDownSince = 0;
    if (s.wifiChoosing) s.wifiChooser.upOn(s.wifiList.find(ssid));  // on it already: the chooser goes on from there
  } else {
    s.wifiDownSince = stamp(millis());  // the new network gets setupAfterMs of its own
    startNetwork();
  }
}

// A request from the page or Bluetooth (1.0.2): no code is checked while wrong ones have locked
// setup; with the right code the board joins the network while setup stays open, and keeps it
// only once it is on it (tryStep). True when the request took the station.
bool takeSetupRequest(SetupPortal *from, const String &ssid, const String &password, String &code) {
  State &s = S();
  unsigned long now = millis();
  unsigned long waitS = 0;
  code.trim();
  if (setupLocked(now, waitS)) {
    answerLocked(from, waitS);
    return false;
  }
  if (ssid.length() == 0 || ssid.length() > 32 || password.length() > 64) {
    answerSetup(from, setupAnswer(SetupState::Invalid), "Enter the network's name (and its password).");
    return false;
  }
  if (!setupCodeAccepted(code)) {
    wrongSetupCode(from, now);
    return false;
  }
  s.codeFailures = 0;  // the person has the code: what went before were slips
  s.nextLockMs = SETUP_LOCK_MS;
  if (s.portal != nullptr && !s.portal->keepsStation()) {
    keepSetupNetwork(from, ssid, password, false);  // the hotspot has the radio: kept untried, as before
    return true;
  }
  s.tryFrom = from;
  s.trySsid = ssid;
  s.tryPassword = password;
  s.tryStartedAt = now;
  answerSetup(from, setupAnswer(SetupState::Connecting, ssid.c_str()), "Connecting to \"%s\"...", ssid.c_str());
  say("\nWi-Fi setup: trying \"%s\"\n", ssid.c_str());
  joinNetwork(ssid, password);
  return true;
}

// The network on trial, a step at a time: kept once the board is on it; after the driver's last
// word on it, or SETUP_TRY_MS without one, the phone hears why and the board goes back to the
// Wi-Fi it had, setup still open (1.0.2).
void tryStep() {
  State &s = S();
  unsigned long now = millis();
  if (s.net->step(now)) {
    String ssid = s.trySsid, password = s.tryPassword;
    keepSetupNetwork(s.tryFrom, ssid, password, true);
    return;
  }
  bool settled = false;
  JoinProblem problem = s.net->joinProblem(settled);
  if (now - s.tryStartedAt < SETUP_TRY_MS && !(settled && problem != JoinProblem::None)) return;
  const char *ssid = s.trySsid.c_str();
  if (problem == JoinProblem::WrongPassword) {
    answerSetup(s.tryFrom, setupAnswer(SetupState::WrongPassword, ssid),
                "Wrong password for \"%s\": nothing was saved. Check it and try again.", ssid);
  } else if (problem == JoinProblem::NotFound) {
    answerSetup(s.tryFrom, setupAnswer(SetupState::NotFound, ssid),
                "The board cannot find \"%s\": nothing was saved. Check the name, and that the network is 2.4 GHz and in reach.",
                ssid);
  } else {
    answerSetup(s.tryFrom, setupAnswer(SetupState::Timeout, ssid), "The board could not join \"%s\" in %lu s: nothing was saved. Try again.",
                ssid, SETUP_TRY_MS / 1000);
  }
  String why = s.net->downReason();
  sayWarn("Wi-Fi setup: \"%s\" not joined (%s), nothing saved\n", ssid, why.length() > 0 ? why.c_str() : "no answer");
  s.tryFrom = nullptr;
  s.trySsid = "";
  s.tryPassword = "";
  startNetwork();  // the Wi-Fi the board had, if any
}

void endLinger() {
  State &s = S();
  if (s.lingering == nullptr) return;
  s.lingering->end();
  s.lingering = nullptr;
}

// The hotspot after a network from its page was kept (1.0.2): its page shows "Reaching IoTAPS"
// until the board is online, then says so; the hotspot goes SETUP_ONLINE_MS later, or after
// SETUP_LINGER_MS without IoTAPS (the network is kept either way).
void lingerStep() {
  State &s = S();
  if (s.lingering == nullptr) return;
  s.lingering->serve();
  unsigned long now = millis();
  if (!s.lingerOnline && s.linked) {
    s.lingerOnline = true;
    s.lingerAt = now;
    String ip = s.net->ip();
    answerSetup(s.lingering, setupAnswer(SetupState::Online, s.conn.wifiSsid.c_str(), 0, ip.c_str()),
                "Online: the board reached IoTAPS on \"%s\". You may close this page.", s.conn.wifiSsid.c_str());
  }
  if (now - s.lingerAt >= (s.lingerOnline ? SETUP_ONLINE_MS : SETUP_LINGER_MS)) endLinger();
}

// Wi-Fi recovery (Library v1): setup opens once the Wi-Fi itself has been down for setupAfterMs,
// at any time, and never while the network is up (IoTAPS out of reach is not a Wi-Fi problem:
// the board only retries). Only where a phone can send a network (the hotspot, Bluetooth) and
// the board can keep it; boards with neither, and boards with several networks (another one
// takes over), only retry. After configSkipLimit windows in a row without a new network the
// board stops opening setup until the Wi-Fi was back.
bool setupDue(unsigned long now) {
  State &s = S();
  if (!s.net->needsSsid() || (s.multi != nullptr && s.net == s.multi) || !s.storeReady) return false;
  if (s.plat->setupPortal() == nullptr && s.plat->bleSetupPortal() == nullptr) return false;
  if (s.wifiDownSince == 0 || now - s.wifiDownSince < s.cfg.setupAfterMs) return false;
  // IOTAPS_SKIP_AUTO (the default, 1.0.2): a board that reached IoTAPS since it started has a
  // working Wi-Fi that is only away (a router off): two windows, then it only retries.
  uint8_t skipLimit = s.cfg.configSkipLimit == IOTAPS_SKIP_AUTO ? (s.links > 0 ? 2 : 0) : s.cfg.configSkipLimit;
  if (skipLimit > 0 && s.setupSkips >= skipLimit) {
    if (!s.skipLimitSaid) {
      say("\nWi-Fi setup closed %u times without a new network: only retrying \"%s\" now (setConfigSkipLimit)\n",
          (unsigned)s.setupSkips, s.conn.wifiSsid.c_str());
    }
    s.skipLimitSaid = true;
    return false;
  }
  return true;
}

// In setup, a step at a time: the page's answer, or the network it sent on trial (1.0.2); with
// the station free the board's own Wi-Fi, which closes setup when it is back; after
// configTimeoutMs back to the board's Wi-Fi.
void setupStep() {
  State &s = S();
  if (s.tryFrom != nullptr) {
    // One network at a time: the page and its status keep going out, a network sent meanwhile
    // waits for the outcome (1.0.2).
    if (s.portal != nullptr) s.portal->serve();
    if (s.ble != nullptr) s.ble->serve();
    tryStep();
    return;
  }
  String ssid, password, code;
  // The hotspot's page and Bluetooth take the same request, checked the same way.
  SetupPortal *from = nullptr;
  if (s.portal != nullptr && s.portal->poll(ssid, password, code)) {
    from = s.portal;
  } else if (s.ble != nullptr && s.ble->poll(ssid, password, code)) {
    from = s.ble;
  }
  if (from != nullptr && takeSetupRequest(from, ssid, password, code)) return;
  // The board keeps trying its own network meanwhile and closes setup when it is back: Bluetooth
  // leaves the radio to the Wi-Fi, and the hotspot runs beside the station while no phone is on
  // it (1.0.2; before, the hotspot had the radio for the whole window).
  bool retrying = s.conn.wifiSsid.length() > 0 && (s.portal != nullptr || s.ble != nullptr) &&
                  (s.portal == nullptr || s.portal->stationRetries());
  if (retrying && wifiStep(millis())) {
    say("\nWi-Fi \"%s\" is back: %s setup closed\n", s.conn.wifiSsid.c_str(), s.portal != nullptr ? "hotspot" : "Bluetooth");
    endSetup();
    s.setupSkips = 0;
    s.skipLimitSaid = false;
    s.wifiDownSince = 0;
    return;
  }
  unsigned long limit = s.cfg.configTimeoutMs;
  if (s.conn.wifiSsid.length() > 0 && limit > 0 && millis() - s.setupStartedAt >= limit) {
    if (s.setupSkips < 255) s.setupSkips++;
    say("Wi-Fi setup closed after %lu s without a new network: trying \"%s\" again\n", limit / 1000,
        s.conn.wifiSsid.c_str());
    endSetup();
    s.wifiDownSince = stamp(millis());  // setupAfterMs of trying before the next window
    s.offlineSince = millis();
    if (!retrying) startNetwork();
  }
}


// -- A Wi-Fi change from IoTAPS (1.0.2, WifiChange.h) ---------------------------------------

// Where the board takes them: a device-ID login with Wi-Fi, a store and a cipher, not with
// several kinds of network (MultiNetwork).
bool takesWifiChanges();

// How a change went, in the attribute wifi_change_ack (sent with the next values).
void ackWifiChange(const String &id, const char *state, const String &ssid, const char *reason) {
  State &s = S();
  Guard guard;
  JsonObject attributes = s.attributes.as<JsonObject>();
  if (attributes.isNull()) attributes = s.attributes.to<JsonObject>();
  JsonObject ack = attributes["wifi_change_ack"].to<JsonObject>();
  ack["id"] = id;
  ack["state"] = state;
  ack["ssid"] = ssid;
  if (reason != nullptr && reason[0] != '\0') ack["reason"] = reason;
  s.attributesDue = true;
}

// {"schema_version":1,"id","op","ssid","password_sealed"} on .../wifi (network context). A
// network to add or keep alone is tried first (wifiChangeStep); one to remove goes at once,
// unless it is the one in use.
void onWifiChange(const char *payload, size_t length) {
  State &s = S();
  JsonDocument doc;
  WifiChangeOrder order;
  if (deserializeJson(doc, payload, length) != DeserializationError::Ok || !readWifiChange(doc.as<JsonVariantConst>(), order)) return;
  if (order.id == s.lastChangeId || (s.changeOn && order.id == s.change.id)) return;  // QoS 1 brought it again
  if (s.changeOn) {
    ackWifiChange(order.id, "refused", order.ssid, "busy");
    return;
  }
  s.lastChangeId = order.id;
  loadSavedWifi();
  if (order.op == WifiChangeOp::Remove) {
    const char *why = s.savedWifi.find(order.ssid) < 0 ? "not_saved" : order.ssid == s.conn.wifiSsid ? "in_use" : nullptr;
    if (why != nullptr) {
      ackWifiChange(order.id, "refused", order.ssid, why);
      return;
    }
    s.savedWifi.remove(order.ssid);
    saveSavedWifi();
    refreshWifiList();
    if (s.wifiChoosing) s.wifiChooser.upOn(s.wifiList.find(s.conn.wifiSsid));
    say("IoTAPS removed the saved Wi-Fi \"%s\"\n", order.ssid.c_str());
    ackWifiChange(order.id, "removed", order.ssid, nullptr);
    return;
  }
  // The setup keys of the secret and, during a rotation, of the next one, as the setup codes.
  uint8_t keys[2][SETUP_KEY_LENGTH];
  uint8_t count = 0;
  setupKeyOf(s.conn.password.c_str(), keys[count++]);
  if (s.rotPending.length() > 0) setupKeyOf(s.rotPending.c_str(), keys[count++]);
  String password;
  bool opened = openWifiPassword(*s.plat->aead(), order, keys, count, password);
  volatile uint8_t *bytes = &keys[0][0];
  for (size_t i = 0; i < sizeof(keys); i++) bytes[i] = 0;
  if (!opened) {
    sayWarn("A Wi-Fi change from IoTAPS that this board cannot decrypt: refused\n");
    ackWifiChange(order.id, "refused", order.ssid, "cannot_decrypt");
    return;
  }
  s.change = order;
  s.changePassword = password;
  s.changeOn = true;
  s.changeLeft = false;
  s.changeReverting = false;
  s.changeReason = "";
  say("IoTAPS sent the Wi-Fi \"%s\": trying it, back to \"%s\" if IoTAPS is not reached over it in %lu s\n", order.ssid.c_str(),
      s.conn.wifiSsid.c_str(), WIFI_CHANGE_TRIAL_MS / 1000);
}

// The change on trial, a step at a time: IoTAPS is left cleanly (it shows the board in Wi-Fi
// setup, so offline alerts wait) and the network joined; IoTAPS reached over it keeps it
// (wifiChangeLinked). Without IoTAPS in WIFI_CHANGE_TRIAL_MS, or once the driver's word on it
// is final (a wrong password, not found), the board goes back to the network it had.
void wifiChangeStep() {
  State &s = S();
  if (!s.changeOn || s.changeReverting) return;
  unsigned long now = millis();
  if (!s.changeLeft) {
    disconnectCleanly(P::REASON_SETUP);
    joinNetwork(s.change.ssid, s.changePassword);
    s.changeLeft = true;
    s.changeAt = now;
    s.networkReported = false;
    return;
  }
  bool settled = false;
  JoinProblem problem = s.net->joinProblem(settled);
  bool refused = settled && problem != JoinProblem::None && now - s.changeAt >= WifiChooser::MIN_TURN_MS;
  if (!refused && now - s.changeAt < WIFI_CHANGE_TRIAL_MS) return;
  s.changeReason = !refused                                  ? (s.networkReported ? "no_iotaps" : "timeout")
                   : problem == JoinProblem::WrongPassword ? "wrong_password"
                                                           : "not_found";
  sayWarn("\nWi-Fi \"%s\" from IoTAPS not kept (%s): back to \"%s\"\n", s.change.ssid.c_str(), s.changeReason.c_str(),
          s.conn.wifiSsid.c_str());
  s.changeReverting = true;
  s.networkReported = false;
  startNetwork();
}

// IoTAPS reached: over the network on trial it is the board's now (first among the saved ones;
// alone for "replace", the sketch's set aside), or back over the one it had; IoTAPS hears which.
void wifiChangeLinked() {
  State &s = S();
  if (!s.changeOn) return;
  if (s.changeReverting) {
    ackWifiChange(s.change.id, "reverted", s.change.ssid, s.changeReason.c_str());
  } else {
    if (s.change.op == WifiChangeOp::Replace) {
      s.savedWifi.clear();
      s.savedWifi.aside = s.sketchWifiCount > 0;
    }
    s.conn.wifiSsid = s.change.ssid;
    s.conn.wifiPassword = s.changePassword;
    saveWifi(s.change.ssid, s.changePassword);
    if (s.wifiChoosing) s.wifiChooser.upOn(s.wifiList.find(s.change.ssid));
    say("Wi-Fi \"%s\" from IoTAPS kept\n", s.change.ssid.c_str());
    ackWifiChange(s.change.id, "kept", s.change.ssid, nullptr);
  }
  s.changeOn = false;
  s.changePassword = "";
}

// -- Secret rotation --------------------------------------------------------------------------
// IoTAPS sends the next secret on .../rotate; the board keeps it, says so (attribute
// rotation_ack), and IoTAPS changes the broker's password, which drops the board. It then
// connects with the next secret first and falls back to the one it had, keeping whichever works.
// A secret kept from a rotation replaces the compiled (or saved) one only while that is still
// the one the board started with: flashing a new secret always wins.

String fingerprint(const String &secret) {
  uint32_t hash = 2166136261u;
  for (unsigned i = 0; i < secret.length(); i++) hash = (hash ^ (uint8_t)secret[i]) * 16777619u;
  char out[9];
  snprintf(out, sizeof(out), "%08lx", (unsigned long)hash);
  return out;
}

bool rotates() {
  State &s = S();
  return s.storeReady && s.hasConnection && s.conn.topic.startsWith("v1/d/");
}

bool takesWifiChanges() {
  State &s = S();
  return rotates() && s.net != nullptr && s.net->needsSsid() && s.plat->aead() != nullptr && !(s.multi != nullptr && s.net == s.multi);
}

void saveRotation(const String &current) {
  State &s = S();
  JsonDocument doc;
  doc["from"] = s.rotFrom;
  if (current.length() > 0) doc["current"] = current;
  if (s.rotPending.length() > 0) {
    doc["pending"] = s.rotPending;
    doc["id"] = s.rotId;
  }
  String json;
  serializeJson(doc, json);
  s.store->saveRotation(json);
}

// At begin(): a secret from an earlier rotation, if the board still starts from the same one.
void applyRotation() {
  State &s = S();
  if (!rotates()) return;
  s.rotFrom = fingerprint(s.conn.password);
  String json;
  JsonDocument doc;
  if (!s.store->loadRotation(json) || deserializeJson(doc, json.c_str(), json.length()) != DeserializationError::Ok) return;
  if (s.rotFrom != (doc["from"] | "")) return;  // a new secret was flashed: it wins
  const char *current = doc["current"] | "";
  if (current[0] != '\0') s.conn.password = current;
  s.rotPending = doc["pending"] | "";
  s.rotId = doc["id"] | "";
}

bool urlSafe(const char *text, size_t most) {
  size_t n = 0;
  for (; text[n]; n++) {
    char c = text[n];
    if (n >= most || !(isalnum((unsigned char)c) || c == '-' || c == '_')) return false;
  }
  return n >= 16;
}

// {"schema_version":1,"rotation_id":"...","secret":"..."} on .../rotate (network context).
void onRotate(const char *payload, size_t length) {
  State &s = S();
  JsonDocument doc;
  if (!rotates() || deserializeJson(doc, payload, length) != DeserializationError::Ok || (doc["schema_version"] | 0) != 1) return;
  const char *id = doc["rotation_id"] | "";
  const char *secret = doc["secret"] | "";
  size_t idLength = strlen(id);
  for (size_t i = 0; i < idLength; i++) {
    if (!isalnum((unsigned char)id[i])) return;
  }
  if (idLength < 8 || idLength > 32 || !urlSafe(secret, 64)) return;
  if (s.rotId != id && s.conn.password != secret) {
    s.rotPending = secret;
    s.rotId = id;
    s.rotPendingFailed = false;
    saveRotation(fingerprint(s.conn.password) != s.rotFrom ? s.conn.password : String());
    say("IoTAPS sent a new secret: kept, and used once IoTAPS switches to it\n");
  }
  Guard guard;
  JsonObject attributes = s.attributes.as<JsonObject>();
  if (attributes.isNull()) attributes = s.attributes.to<JsonObject>();
  attributes["rotation_ack"] = id;
  s.attributesDue = true;
}

// The password for this attempt: the next secret first, unless it failed on this connection.
const char *connectPassword() {
  State &s = S();
  s.rotUsingPending = s.rotPending.length() > 0 && !s.rotPendingFailed;
  return s.rotUsingPending ? s.rotPending.c_str() : s.conn.password.c_str();
}

void connectedWith() {
  State &s = S();
  if (!s.rotUsingPending) return;
  s.conn.password = s.rotPending;
  s.rotPending = "";
  saveRotation(s.conn.password);
  say("Connected with the new secret\n");
}

// -- Readings kept offline ----------------------------------------------------------------------

unsigned long sendEveryMs();
size_t budget();

// What the ring may hold: the sketch's offlineStoreKb, else what IoTAPS said (0 until it has).
// The ring keeps what IoTAPS said with its own meta record.
void configureStore() {
  State &s = S();
  LogFiles *files = s.storeReady && s.store != nullptr ? s.store->logFiles() : nullptr;
  s.offline.begin(files, 0);
  s.platformStoreKb = s.offline.platformKb();
  long kb = s.cfg.offlineStoreKb >= 0 ? s.cfg.offlineStoreKb : (s.platformStoreKb > 0 ? s.platformStoreKb : 0);
  s.offline.begin(files, (size_t)kb * 1024UL);
}

// {"store": {"max_kb": 64}} in the retained config: this platform takes measured_at, and lets a
// board keep that much. Remembered, so a board that starts offline already knows.
void readStoreSetting(JsonObjectConst store) {
  State &s = S();
  if (store.isNull()) return;
  long kb = store["max_kb"] | -1L;
  if (kb < 0 || kb > 1024 || kb == s.platformStoreKb) return;
  s.offline.setPlatformKb(kb);
  configureStore();
}

// One line per reading: "<time> <uptime ms> <boot id> <message id> <metrics JSON>". The time
// is 0 when the clock was not set yet; the uptime and the boot then give it later.
// Offline, at the Send every pace: the queued values become one line in the ring.
void storeOffline() {
  State &s = S();
  if (!s.offline.storing() || millis() - s.lastPublish < sendEveryMs()) return;
  String values;
  {
    Guard guard;
    JsonObject all = s.metrics.as<JsonObject>();
    if (all.isNull() || all.size() == 0) return;
    serializeJson(all, values);
    s.metrics.clear();
    s.urgent = false;
  }
  s.sequence++;
  time_t now = currentTime();
  char head[80];
  snprintf(head, sizeof(head), "%lu %lu %s %s-%lu ", (unsigned long)(now >= P::CLOCK_VALID_AFTER ? now : 0), millis(),
           s.bootId, s.bootId, s.sequence);
  s.lastPublish = millis();
  bool kept = s.offline.push(String(head) + values);
  if (!s.storingSaid) {
    if (kept) {
      say("Offline: readings are kept in flash and sent when IoTAPS is back\n");
    } else {
      sayError("Offline: the flash refused a reading\n");
    }
  }
  s.storingSaid = true;
}

// Online: the kept readings, oldest first, a few a second, each at the time it was taken.
void drainStored() {
  State &s = S();
  if (s.platformStoreKb < 0 || !s.offline.available() || millis() - s.lastDrainAt < 250) return;
  String text;
  if (!s.offline.peek(text)) {
    if (s.drained > 0) {
      say("Sent %lu readings kept offline\n", s.drained);
      s.drained = 0;
      s.offline.release();
    }
    return;
  }
  s.lastDrainAt = millis();
  // "<time> <uptime> <boot> <id> {...}": four words, then the metrics.
  const char *p = text.c_str();
  char *end = nullptr;
  unsigned long at = strtoul(p, &end, 10);
  unsigned long uptime = end != nullptr && *end == ' ' ? strtoul(end + 1, &end, 10) : 0;
  const char *boot = end != nullptr && *end == ' ' ? end + 1 : nullptr;
  const char *bootEnd = boot != nullptr ? strchr(boot, ' ') : nullptr;
  const char *id = bootEnd != nullptr ? bootEnd + 1 : nullptr;
  const char *idEnd = id != nullptr ? strchr(id, ' ') : nullptr;
  if (idEnd == nullptr || idEnd[1] != '{' || idEnd - id > 47 || bootEnd - boot > 15) {
    s.offline.pop();  // not a reading: never blocks the rest
    return;
  }
  size_t used = (size_t)(idEnd + 1 - p);
  String bootText = text.substring((size_t)(boot - p), (size_t)(bootEnd - p));
  String idText = text.substring((size_t)(id - p), (size_t)(idEnd - p));
  time_t measured = (time_t)at;
  time_t now = currentTime();
  if (measured < P::CLOCK_VALID_AFTER && now >= P::CLOCK_VALID_AFTER && bootText == s.bootId) {
    measured = now - (time_t)((millis() - uptime) / 1000UL);  // taken before the clock was set, in this boot
  }
  if (measured < P::CLOCK_VALID_AFTER) {
    s.offline.pop();  // taken before a restart, with no clock: its time is unknown
    return;
  }
  char sentAt[25], measuredAt[25];
  P::formatUtc(now, sentAt, sizeof(sentAt));
  P::formatUtc(measured, measuredAt, sizeof(measuredAt));
  String payload = String("{\"schema_version\":1,\"message_id\":\"") + idText + "\",\"sent_at\":\"" + sentAt +
                   "\",\"measured_at\":\"" + measuredAt + "\",\"metrics\":" + (text.c_str() + used) + "}";
  if (payload.length() > budget()) {
    s.offline.pop();
    return;
  }
  if (publishMessage(s.conn.topic.c_str(), payload.c_str(), payload.length(), false, 1)) {
    s.offline.pop();
    s.drained++;
  }
}

// -- Groups (Library v1) ---------------------------------------------------------------------------

// The oldest waiting group, and the sequence it was first sent with (0: not sent yet).
bool takeGroup(String &group, unsigned long &sequence) {
  State &s = S();
  Guard guard;
  if (s.groupCount == 0) return false;
  group = s.groups[0];
  sequence = s.groupSequences[0];
  return true;
}

// The oldest group's sequence, while it is still `group`: endGroup() drops the oldest when 8
// wait, also while the network side sends it.
void markGroup(const String &group, unsigned long sequence) {
  State &s = S();
  Guard guard;
  if (s.groupCount > 0 && s.groups[0] == group) s.groupSequences[0] = sequence;
}

void dropGroup(const String &group) {
  State &s = S();
  Guard guard;
  if (s.groupCount == 0 || s.groups[0] != group) return;
  for (uint8_t i = 1; i < s.groupCount; i++) {
    s.groups[i - 1] = s.groups[i];
    s.groupSequences[i - 1] = s.groupSequences[i];
  }
  s.groupCount--;
  s.groups[s.groupCount] = String();
  s.groupSequences[s.groupCount] = 0;
}

// Online: one group a quarter second, as its own envelope with measured_at. A group the broker
// did not acknowledge is sent again with the message ID it had (1.0.3): an acknowledgement can
// be late while the message arrived, and IoTAPS keeps one message per ID.
void sendGroups() {
  State &s = S();
  String group;
  unsigned long sequence = 0;
  if (millis() - s.lastGroupAt < 250 || !takeGroup(group, sequence)) return;
  s.lastGroupAt = millis();
  int space = group.indexOf(' ');
  unsigned long long at = strtoull(group.c_str(), nullptr, 10);
  JsonDocument metrics;
  if (space < 0 || deserializeJson(metrics, group.c_str() + space + 1, group.length() - space - 1) != DeserializationError::Ok) {
    dropGroup(group);
    return;
  }
  if (sequence == 0) {
    sequence = ++s.sequence;
    markGroup(group, sequence);
  }
  JsonDocument doc;
  P::EnvelopeHeader header = {s.bootId, sequence, currentTime()};
  P::buildEnvelope(doc, header, metrics.as<JsonObjectConst>(), JsonObjectConst());
  if (at >= (unsigned long long)P::CLOCK_VALID_AFTER * 1000ULL) {
    char measured[32];
    P::formatUtcMs(at, measured, sizeof(measured));
    doc["measured_at"] = measured;
  }
  String payload;
  serializeJson(doc, payload);
  if (payload.length() > budget()) {
    sayWarn("A group of %u values is too large for one message: dropped\n", (unsigned)metrics.as<JsonObject>().size());
    dropGroup(group);
    return;
  }
  if (publishMessage(s.conn.topic.c_str(), payload.c_str(), payload.length(), false, 1)) {
    say("#%lu sent (a group of %u values), acknowledged by the broker\n", sequence, (unsigned)metrics.as<JsonObject>().size());
    dropGroup(group);
  }
}

void storeGroups();
void groupStepOf(bool online) {
  if (online) {
    sendGroups();
  } else {
    storeGroups();
  }
}

// Offline, where the board keeps readings in flash: each waiting group becomes a kept reading
// at its time (to the second), sent with the others when IoTAPS is back.
void storeGroups() {
  State &s = S();
  if (!s.offline.storing()) return;
  String group;
  unsigned long sequence = 0;
  while (takeGroup(group, sequence)) {
    int space = group.indexOf(' ');
    unsigned long long at = strtoull(group.c_str(), nullptr, 10);
    if (space < 0) {
      dropGroup(group);
      continue;
    }
    // A group sent before keeps its message ID: IoTAPS may have it already (1.0.3).
    if (sequence == 0) sequence = ++s.sequence;
    char head[80];
    unsigned long seconds = at >= (unsigned long long)P::CLOCK_VALID_AFTER * 1000ULL ? (unsigned long)(at / 1000ULL) : 0;
    snprintf(head, sizeof(head), "%lu %lu %s %s-%lu ", seconds, millis(), s.bootId, s.bootId, sequence);
    if (!s.offline.push(String(head) + (group.c_str() + space + 1))) break;
    dropGroup(group);
  }
}

void queueEvent(IoTAPSEventRegistrar::Event event) {
  Guard guard;
  State &s = S();
  uint8_t &count = event == IoTAPSEventRegistrar::Connected ? s.connectedEvents : s.disconnectedEvents;
  if (count < 250) count++;
}

// -- The connection: compiled in, else saved by the console ---------------------------------

bool saveConnection(const P::Connection &c) {
  State &s = S();
  if (!s.storeReady) return false;
  JsonDocument doc;
  P::connectionJson(c, doc);
  String json;
  serializeJson(doc, json);
  return s.store->saveConnection(json);
}

bool loadConnection() {
  State &s = S();
  if (hasText(s.cfg.deviceId)) {
    const IoTAPSConfig &cfg = s.cfg;
    s.conn = P::deviceConnection(cfg.deviceId, cfg.secret, cfg.host, cfg.port, cfg.rootCa);
    s.conn.wifiSsid = s.compiledSsid;
    s.conn.wifiPassword = s.compiledPassword;
    if (hasText(cfg.deviceName)) s.conn.name = cfg.deviceName;
    s.savedConnection = false;
    if (!P::looksLikeDeviceId(cfg.deviceId)) {
      say("\"%s\" does not look like a device ID (dev_... or a UUID from the device's Connect tab). Did you pass the "
          "Wi-Fi name or password instead? begin(ssid, password, deviceId, secret)\n",
          cfg.deviceId);
    }
    if (!hasText(cfg.secret)) say("No secret given: copy it from the device's Connect tab\n");
    return true;
  }
  if (compiledIn()) {
    const IoTAPSConfig &cfg = s.cfg;
    s.conn.wifiSsid = s.compiledSsid;
    s.conn.wifiPassword = s.compiledPassword;
    s.conn.name = cfg.deviceName;
    s.conn.host = hasText(cfg.host) ? cfg.host : P::defaultHost();
    s.conn.port = cfg.port != 0 ? cfg.port : P::defaultPort();
    s.conn.clientId = cfg.clientId;
    s.conn.username = cfg.username;
    s.conn.password = cfg.password;
    s.conn.topic = cfg.topic;
    s.conn.caPem = hasText(cfg.rootCa) ? cfg.rootCa : P::defaultRootCa();
    s.savedConnection = false;
    return true;
  }
  if (!s.storeReady) return false;
  String json, why;
  if (!s.store->loadConnection(json)) return false;
  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, json.c_str(), json.length());  // one JSON reader in the image
  if (error) {
    why = error.c_str();
  } else if (P::readConnection(doc, s.conn, s.net->needsSsid(), why)) {
    s.savedConnection = true;
    return true;
  }
  sayError("The saved connection cannot be used (%s): set the board up again from IoTAPS\n", why.c_str());
  return false;
}

// -- Setup protocol 1: the IoTAPS console over the serial port ------------------------------

void sendReady() {
  State &s = S();
  if (s.console == nullptr) return;
  JsonDocument doc;
  doc["proto"] = 1;
  // Setup protocol 2 (Library v1): the console may send only the device ID and the secret.
  JsonArray protos = doc["protos"].to<JsonArray>();
  protos.add(1);
  protos.add(2);
  doc["firmware"] = s.cfg.firmware;
  doc["board"] = (s.cfg.board != nullptr && s.cfg.board[0] != '\0') ? s.cfg.board : s.plat->chip();
  doc["source"] = compiledIn() ? "sketch" : s.conn.clientId.length() > 0 ? "saved" : "none";
  doc["device"] = s.conn.clientId;
  doc["features"] = features();
  doc["waiting"] = s.consoleHold;
  String json;  // through a String: the image then carries one JSON writer, not two
  serializeJson(doc, json);
  s.console->print("IOTAPS:READY ");
  s.console->println(json);
}

void handleConsoleLine(const String &line) {
  State &s = S();
  Stream &out = *s.console;
  if (line == "IOTAPS:HELLO") {
    s.consoleHold = true;
    s.consoleHoldAt = millis();
    sendReady();
    return;
  }
  if (line == "IOTAPS:FORGET") {
    if (s.storeReady) s.store->forgetConnection();
    out.println("IOTAPS:OK");
    restartNow(PLANNED_CONSOLE);
    return;
  }
  // Wi-Fi only: {"ssid": ..., "password": ...}, also for a sketch with its login compiled in.
  if (line.startsWith("IOTAPS:WIFI ")) {
    JsonDocument wifi;
    const char *ssid = "";
    if (deserializeJson(wifi, line.c_str() + 12, line.length() - 12) == DeserializationError::Ok) ssid = wifi["ssid"] | "";
    if (ssid[0] == '\0' || strlen(ssid) > 32 || !saveWifi(ssid, wifi["password"] | "")) {
      out.println("IOTAPS:ERROR the Wi-Fi could not be saved");
      return;
    }
    out.println("IOTAPS:OK");
    out.println("Wi-Fi saved: restarting");
    restartNow(PLANNED_CONSOLE);
    return;
  }
  if (!line.startsWith("IOTAPS:CONFIG ")) return;
  P::Connection received;
  String why;
  JsonDocument doc;
  if (compiledIn()) {
    // The login is in the sketch: the console's setup (protocol 2) may still bring the Wi-Fi.
    const char *ssid = "";
    if (line.length() > 14 && deserializeJson(doc, line.c_str() + 14, line.length() - 14) == DeserializationError::Ok) {
      ssid = doc["wifi_ssid"] | "";
    }
    if (ssid[0] != '\0' && s.compiledSsid.length() == 0 && strlen(ssid) <= 32 && saveWifi(ssid, doc["wifi_password"] | "")) {
      out.println("IOTAPS:OK");
      out.println("Wi-Fi saved: restarting");
      restartNow(PLANNED_CONSOLE);
      return;
    }
    why = "this firmware has its connection compiled in";
  } else if (!s.storeReady) {
    why = "no storage for the connection: flash the firmware again";
  } else if (line.length() < 14 || deserializeJson(doc, line.c_str() + 14, line.length() - 14) != DeserializationError::Ok) {
    why = "the connection is not JSON";
  } else if (P::readConnection(doc, received, s.net->needsSsid(), why) && !saveConnection(received)) {
    why = "cannot save the connection";
  } else if (why.length() == 0 && received.wifiSsid.length() > 0) {
    saveWifi("", "");  // the console's Wi-Fi is the newest: a network saved earlier gives way
  }
  if (why.length() > 0) {
    out.print("IOTAPS:ERROR ");
    out.println(why);
    return;
  }
  out.println("IOTAPS:OK");
  out.println("Connection saved: restarting");
  restartNow(PLANNED_CONSOLE);
}

void queueConsoleLine(const String &line);

// The console talks one line at a time: IOTAPS: lines are setup protocol 1, other lines the
// serial console's commands (Library v1).
void serviceSerial() {
  State &s = S();
  if (s.console == nullptr || !iotapsConsoleAllowed()) return;
  while (s.console->available() > 0) {
    char c = s.console->read();
    if (c == '\n') {
      s.serialLine.trim();
      if (s.serialLine.startsWith("IOTAPS:")) {
        handleConsoleLine(s.serialLine);
      } else {
        queueConsoleLine(s.serialLine);  // a command for the serial console (Library v1)
      }
      s.serialLine = "";
    } else if (s.serialLine.length() < MAX_SERIAL_LINE) {
      s.serialLine += c;
    }
  }
}

void lostConnection();

// The console's part of a network step; never waits. True while the console has the board:
// for a moment after start (the console resets the board, then says hello), for as long as
// there is no connection, and while the console holds it after a hello. The LED blinks then
// and the network step goes no further.
bool consoleStep() {
  State &s = S();
  serviceSerial();
  unsigned long now = millis();
  bool listening = s.console != nullptr && s.hasConnection && now - s.begunAt < LISTEN_AT_START_MS;
  bool unconfigured = !s.hasConnection;
  if (s.consoleHold && now - s.consoleHoldAt >= HOLD_FOR_CONSOLE_MS) s.consoleHold = false;
  if (s.consoleHold && s.mqtt != nullptr && s.mqtt->connected()) {
    disconnectCleanly(P::REASON_CONSOLE);
    if (s.linked) lostConnection();
  }
  bool busy = listening || unconfigured || s.consoleHold;
  if (!busy) {
    if (s.consoleBlinked) {
      setLed(s.boardLedOn);
      s.consoleBlinked = false;
      if (!s.linked) s.offlineSince = now;  // time with the console does not count as offline
    }
    return false;
  }
  if (unconfigured && !s.consoleHold && s.console != nullptr && now - s.lastReadyAt >= READY_EVERY_MS) {
    s.console->println("Not set up yet: open the device in IoTAPS, Connect, Flash firmware, Set up only");
    sendReady();
    s.lastReadyAt = now;
  }
  if (s.console != nullptr) {
    setLed((now / 250) % 2 == 0);
    s.consoleBlinked = true;
  }
  return true;
}

// -- Updates over the air -------------------------------------------------------------------

void reportOta() {
  State &s = S();
  Guard guard;
  if (s.attributes.as<JsonObject>().isNull()) s.attributes.to<JsonObject>();
  s.attributes["ota_status"] = s.otaStatus.substring(0, 250);
  s.attributes["ota_id"] = s.otaId.substring(0, 64);
  s.attributesDue = true;
}

void onOta(const char *payload, size_t length) {
  State &s = S();
  P::OtaOrder order;
  String why;
  if (!P::parseOtaOrder(payload, length, order, why)) {
    if (why.length() == 0) {
      say("Ignored an update order that is not schema version 1\n");
      return;
    }
    s.otaId = order.id;
    s.otaStatus = why;
  } else if (s.updater == nullptr) {
    s.otaId = order.id;
    s.otaStatus = "failed: not supported on this board";
  } else if ((why = otaRefusal(order, s.cfg.firmware)).length() > 0) {
    // The platform's signature (keys built in), checked before anything is downloaded (1.0.2).
    sayError("Update refused: %s\n", why.c_str());
    s.otaId = order.id;
    s.otaStatus = "failed: " + why;
  } else if (order.templateId.length() > 0 && hasText(defines.templateId) && order.templateId != defines.templateId) {
    // Another device type's image: this board keeps its firmware.
    s.otaId = order.id;
    s.otaStatus = "failed: the image is for device type " + order.templateId + ", this board is " + defines.templateId;
  } else if (order.size > s.updater->space()) {
    s.otaId = order.id;
    s.otaStatus = "failed: the image (" + String((unsigned long)order.size) + " bytes) does not fit the update partition";
  } else {
    s.otaOrder = order;
    s.otaId = order.id;
    s.otaPending = true;
    s.otaStatus = "downloading " + order.version;
  }
  reportOta();
}

void publishAll(bool force);
void readTelemetrySettings(const char *payload, size_t length);
void otaFailed(const String &why) {
  State &s = S();
  sayError("Update failed: %s\n", why.c_str());
  s.otaStatus = "failed: " + why;
  reportOta();
  iotapsOtaFailed();
}

// Reports "downloading", keeps the connection for the image that comes next (it may be the
// console's firmware, with nothing compiled in), frees the MQTT connection for the download,
// and restarts into the new image. A failed update reports why and keeps running.
void runOta() {
  State &s = S();
  s.otaPending = false;
  publishAll(true);
  // The next image needs the connection: saved here, or compiled into it (a board without
  // storage takes only images built with its login; a trial boot that cannot connect goes back).
  bool compiledOnly = s.store == nullptr && hasText(s.cfg.deviceId);
  if (!s.savedConnection && !saveConnection(s.conn) && !compiledOnly) {
    otaFailed("cannot save the connection for the new firmware");
    return;
  }
  disconnectCleanly(P::REASON_UPDATE);
  s.mqtt->close();
  if (s.linked) lostConnection();
  markStep(STEP_OTA);
  say("Downloading firmware %s (%u bytes)\n", s.otaOrder.version.c_str(), (unsigned)s.otaOrder.size);
  OtaDownload download(*s.net, *s.updater, *s.plat);
  String why = download.run(s.otaOrder);
  if (why.length() > 0) {
    otaFailed(why);
    return;
  }
  say("Update %s\n", (UPDATED_TO + s.otaOrder.version).c_str());
  if (s.storeReady) {
    s.store->saveOtaOutcome(s.otaOrder.id, UPDATED_TO + s.otaOrder.version);
    if (s.probation) {
      // This firmware is the previous one of the next: its probation ends with it (1.0.2).
      JsonDocument stats;
      readStats(stats);
      stats.remove("probation");
      writeStats(stats);
    }
  }
  restartNow(PLANNED_UPDATE);
}

// -- Commands -------------------------------------------------------------------------------

// Called from the MQTT session's loop: only queues, so handlers run in loop(), never here.
bool onTrustMessage(const char *topic, const char *payload, size_t length);
void onMessage(const char *topic, const char *payload, size_t length) {
  State &s = S();
  if (defines.dump != nullptr) defines.dump("<", topic, payload, length);
  if (s.otaTopic == topic) {
    onOta(payload, length);
    return;
  }
  if (s.rotateTopic.length() > 0 && s.rotateTopic == topic) {
    onRotate(payload, length);
    return;
  }
  if (s.wifiTopic.length() > 0 && s.wifiTopic == topic) {
    onWifiChange(payload, length);
    return;
  }
  if (onTrustMessage(topic, payload, length)) return;
  if (s.setupTopic == topic) {
    readTelemetrySettings(payload, length);
    Guard guard;
    s.attributesDue = true;  // say what the board follows now
    return;
  }
  if (extrasHooks != nullptr && extrasHooks->message(topic, payload, length)) return;
  P::Command command;
  P::CommandResult result = P::decodeCommand(topic, payload, length, command);
  if (result == P::CommandCleared || result == P::CommandOtherKey) return;
  if (result == P::CommandInvalid) {
    say("Ignored a command that is not schema version 1 on %s\n", topic);
    return;
  }
  if (command.key == P::WIFI_POWER_KEY) {  // the library's own (1.0.2): never the sketch's handlers
    restoreTxPower();
    return;
  }
  Guard guard;
  if (s.queuedCount >= s.queueSize) {
    sayWarn("Too many commands at once: dropped the one for \"%s\" (maxQueuedCommands = %u)\n", command.key.c_str(),
        (unsigned)s.queueSize);
    return;
  }
  s.queued[s.queuedCount++] = command;
}

void remember(const P::Command &command) {
  State &s = S();
  for (size_t i = 0; i < s.rememberedCount; i++) {
    if (s.remembered[i].key == command.key) {
      if (s.remembered[i].value != command.value || s.remembered[i].kind != command.kind) s.commandsDirty = true;
      s.remembered[i] = command;
      return;
    }
  }
  if (s.rememberedCount < s.rememberSize) {
    s.remembered[s.rememberedCount++] = command;
    s.commandsDirty = true;
    return;
  }
  String marker = "," + command.key + ",";
  if (s.forgottenKeys.indexOf(marker) < 0 && s.forgottenKeys.length() < 512) {
    s.forgottenKeys += marker;
    sayWarn("syncVirtual cannot keep \"%s\": %u keys are kept already (maxRemembered)\n", command.key.c_str(),
        (unsigned)s.rememberSize);
  }
}

void dispatch(const P::Command &command) {
  State &s = S();
  struct InHandler {
    bool &flag;
    explicit InHandler(bool &f) : flag(f) { flag = true; }
    ~InHandler() { flag = false; }
  } inHandler(s.inHandler);
  const String &key = command.key;
  IoTAPSParam param(command.value, (IoTAPSParam::Kind)command.kind);
  bool handled = false;
  for (IoTAPSWriteRegistrar *item = IoTAPSWriteRegistrar::head; item != nullptr; item = item->next) {
    if (key == item->key) {
      item->handler(param);
      handled = true;
    }
  }
  for (size_t i = 0; i < s.handlerCount; i++) {
    if (s.handlers[i].key == key && s.handlers[i].handler) {
      s.handlers[i].handler(param);
      handled = true;
    }
  }
  if (!handled && IoTAPSDefaultRegistrar::handler != nullptr) {
    IoTAPSDefaultRegistrar::handler(key.c_str(), param);
    handled = true;
  }
  if (!handled) say("No handler for the command on \"%s\": add IOTAPS_WRITE(%s)\n", key.c_str(), key.c_str());
}

void fireEvent(IoTAPSEventRegistrar::Event event) {
  for (IoTAPSEventRegistrar *item = IoTAPSEventRegistrar::head; item != nullptr; item = item->next) {
    if (item->event == event) item->handler();
  }
}
// -- Events, widget properties, metadata and the viewer ---------------------------------------
// On the device scheme only (v1/d/<device ID>/events | props | meta | viewer). Before begin()
// the scheme is not known yet: what the sketch queues waits, and goes if the login has them.
const unsigned long META_WAIT_MS = 15000;  // setMetadata waits this long for IoTAPS's copy
const uint8_t MAX_PROPERTY_KEYS = 32;
const uint8_t MAX_VIEWER_CHANGES = 8;
Extras &X() {
  State &s = S();
  if (s.extras == nullptr) {
    Guard guard;
    if (s.extras == nullptr) s.extras = new Extras();
  }
  return *s.extras;
}
bool deviceScheme() {
  State &s = S();
  return !s.started || s.conn.topic.startsWith("v1/d/");
}
void extrasTopics() {
  State &s = S();
  Extras &x = X();
  if (x.eventsTopic.length() > 0 || !s.conn.topic.startsWith("v1/d/")) return;
  x.eventsTopic = P::siblingTopic(s.conn.topic, "events");
  x.propsTopic = P::siblingTopic(s.conn.topic, "props");
  x.metaTopic = P::siblingTopic(s.conn.topic, "meta");
  x.viewerTopic = P::siblingTopic(s.conn.topic, "viewer");
}
// One topic at a time; a refusal leaves that one off (an older platform), and the broker may
// close the connection for it, so the next one does not ask again.
void subscribeExtra(String &topic, bool &subscribed, const char *what) {
  if (topic.length() == 0) return;
  if (S().mqtt->subscribe(topic.c_str(), 1)) {
    subscribed = true;
    return;
  }
  if (S().mqtt->failure() == MqttSession::Refused) {
    sayWarn("The broker refused the %s topic: it is off until the next restart\n", what);
    topic = "";
  } else {
    sayWarn("Could not subscribe to the %s topic (error %d); retrying\n", what, S().mqtt->lastError());
  }
}
void extrasSubscribe() {
  if (!deviceScheme()) return;
  extrasTopics();
  Extras &x = X();
  {
    Guard guard;
    x.metaSubscribed = x.viewerSubscribed = false;
    x.metaKnown = false;
    x.metaFresh = true;  // after every connection the handlers hear the values, as commands
    x.metaResubscribe = x.viewerSubscribe = false;  // this connection asks for both anyway
  }
  if (wantMeta()) subscribeExtra(x.metaTopic, x.metaSubscribed, "metadata");
  if (wantViewer()) subscribeExtra(x.viewerTopic, x.viewerSubscribed, "viewer");
}
void viewerIs(bool on) {
  Extras &x = X();
  if (x.viewer == on) return;
  x.viewer = on;
  Guard guard;
  if (x.viewerChanges.length() >= MAX_VIEWER_CHANGES) x.viewerChanges.remove(0, 1);
  x.viewerChanges += on ? '1' : '0';
}
// {"schema_version":1,"values":{...},"by":"platform"}: IoTAPS's copy is the whole set; the
// board's own (sent back by the broker, or retained from before a restart) only adds to it.
void readMetadata(const char *payload, size_t length) {
  Extras &x = X();
  JsonDocument doc;
  if (deserializeJson(doc, payload, length) != DeserializationError::Ok) return;
  JsonObjectConst values = doc["values"];
  if (values.isNull()) return;
  bool platform = strcmp(doc["by"] | "", "platform") == 0;
  Guard guard;
  bool run = platform || x.metaFresh;
  x.metaFresh = false;
  x.metaKnown = true;
  if (platform) x.meta.clear();
  for (JsonPairConst field : values) {
    x.meta[field.key()] = field.value();
    if (run) x.metaHeard[field.key()] = field.value();
  }
}
bool extrasMessage(const char *topic, const char *payload, size_t length) {
  Extras &x = X();
  if (x.viewerTopic.length() > 0 && x.viewerTopic == topic) {
    viewerIs(length == 1 && payload[0] == '1');  // empty: the platform cleared it
    return true;
  }
  if (x.metaTopic.length() > 0 && x.metaTopic == topic) {
    readMetadata(payload, length);
    return true;
  }
  return false;
}
bool metaReady() {
  Extras &x = X();
  JsonObject pending = x.metaPending.as<JsonObject>();
  if (pending.isNull() || pending.size() == 0) return false;
  return x.metaKnown || !x.metaSubscribed || millis() - S().linkedAt >= META_WAIT_MS;
}
bool extrasDue() {
  if (theState == nullptr || theState->extras == nullptr) return false;
  Extras &x = *theState->extras;
  Guard guard;
  JsonObject props = x.props.as<JsonObject>();
  return x.eventCount > 0 || (!props.isNull() && props.size() > 0) || x.metaResubscribe || x.viewerSubscribe || x.configResubscribe || metaReady();
}
void sendEvents() {
  Extras &x = X();
  for (uint8_t sent = 0; sent < 4; sent++) {
    String payload;
    {
      Guard guard;
      if (x.eventCount == 0) return;
      payload = x.events[0];
    }
    if (!publishMessage(x.eventsTopic.c_str(), payload.c_str(), payload.length(), false, 1)) return;
    Guard guard;
    for (uint8_t i = 1; i < x.eventCount; i++) x.events[i - 1] = x.events[i];
    x.events[--x.eventCount] = String();
  }
}
void sendProperties() {
  Extras &x = X();
  for (uint8_t sent = 0; sent < 4; sent++) {
    String key, body;
    JsonDocument taken;
    {
      Guard guard;
      JsonObject all = x.props.as<JsonObject>();
      if (all.isNull() || all.size() == 0) {
        x.props.clear();  // gives the memory back
        return;
      }
      JsonPair first = *all.begin();
      key = first.key().c_str();
      taken.set(first.value());
      all.remove(key);
    }
    JsonDocument doc;
    doc["schema_version"] = P::SCHEMA_VERSION;
    doc["key"] = key;
    doc["properties"] = taken;
    serializeJson(doc, body);
    if (!publishMessage(x.propsTopic.c_str(), body.c_str(), body.length(), false, 1)) {
      Guard guard;
      JsonObject all = x.props.as<JsonObject>();
      if (all.isNull()) all = x.props.to<JsonObject>();
      JsonObject again = all[key].to<JsonObject>();
      for (JsonPair item : taken.as<JsonObject>()) {
        if (again[item.key()].isNull()) again[item.key()] = item.value();  // a newer one stays
      }
      return;
    }
  }
}
void sendMetadata() {
  Extras &x = X();
  String body;
  JsonDocument sent;
  {
    Guard guard;
    if (!metaReady()) return;
    sent.set(x.metaPending);
    x.metaPending.clear();
    for (JsonPair field : sent.as<JsonObject>()) x.meta[field.key()] = field.value();
    JsonDocument doc;
    doc["schema_version"] = P::SCHEMA_VERSION;
    doc["values"] = x.meta;
    serializeJson(doc, body);
  }
  if (body.length() + x.metaTopic.length() + MQTT_OVERHEAD > MQTT_BUFFER || body.length() > 4096) {
    say("setMetadata: the metadata is too large for one message (%u bytes): not sent\n", (unsigned)body.length());
    return;
  }
  if (publishMessage(x.metaTopic.c_str(), body.c_str(), body.length(), true, 1)) return;
  Guard guard;
  for (JsonPair field : sent.as<JsonObject>()) {
    if (x.metaPending[field.key()].isNull()) x.metaPending[field.key()] = field.value();
  }
}
void extrasNetwork(bool online) {
  Extras &x = X();
  if (!online) {
    viewerIs(false);  // nobody sees a board that is offline; the retained copy comes back with it
    return;
  }
  bool config;
  {
    Guard guard;
    config = x.configResubscribe;
    x.configResubscribe = false;
  }
  // localTime() first used after the config came: the broker sends the retained config again.
  if (config && !S().configRefused) S().mqtt->subscribe(S().setupTopic.c_str(), 1);
  if (!deviceScheme()) return;
  extrasTopics();
  bool meta, viewer;
  {
    Guard guard;
    meta = x.metaResubscribe;
    viewer = x.viewerSubscribe;
    x.metaResubscribe = x.viewerSubscribe = false;
  }
  // A SUBSCRIBE again makes the broker send the retained copy again (syncMetadata).
  if (meta && wantMeta()) subscribeExtra(x.metaTopic, x.metaSubscribed, "metadata");
  if (viewer && wantViewer() && !x.viewerSubscribed) subscribeExtra(x.viewerTopic, x.viewerSubscribed, "viewer");
  if (S().mqtt->connected() && x.eventsTopic.length() > 0) sendEvents();
  if (S().mqtt->connected() && x.propsTopic.length() > 0) sendProperties();
  if (S().mqtt->connected() && x.metaTopic.length() > 0) sendMetadata();
}
// What the sketch hears, from IoTAPS.run(): the viewer's changes in order, then the metadata.
void extrasSketch() {
  Extras &x = X();
  String changes;
  JsonDocument heard;
  {
    Guard guard;
    changes = x.viewerChanges;
    x.viewerChanges = "";
    JsonObject waiting = x.metaHeard.as<JsonObject>();
    if (!waiting.isNull() && waiting.size() > 0) {
      heard.set(x.metaHeard);
      x.metaHeard.clear();
    }
  }
  for (unsigned i = 0; i < changes.length(); i++) {
    fireEvent(changes[i] == '1' ? IoTAPSEventRegistrar::ViewerConnected : IoTAPSEventRegistrar::ViewerDisconnected);
  }
  for (JsonPair field : heard.as<JsonObject>()) {
    JsonVariant value = field.value();
    String text;
    IoTAPSParam::Kind kind = IoTAPSParam::Text;
    if (value.is<bool>()) {
      text = value.as<bool>() ? "1" : "0";
      kind = IoTAPSParam::Boolean;
    } else if (value.is<const char *>()) {
      text = value.as<const char *>();
    } else {
      serializeJson(value, text);  // a number as written, a contact or coordinates as JSON
      if (value.is<double>()) kind = IoTAPSParam::Number;
    }
    IoTAPSParam param(text, kind);
    for (IoTAPSMetadataRegistrar *item = IoTAPSMetadataRegistrar::head; item != nullptr; item = item->next) {
      if (strcmp(item->field, field.key().c_str()) == 0) item->handler(param);
    }
  }
}
void extrasFree(Extras *extras) { delete extras; }
// {"time": {"zone": "Europe/Berlin", "tz": "CET-1CEST,M3.5.0,M10.5.0/3"}}: kept as text; localTime()
// reads the rule.
void extrasConfig(const JsonDocument &config) {
  const char *zone = config["time"]["zone"] | (const char *)nullptr;
  const char *rule = config["time"]["tz"] | (const char *)nullptr;
  if (zone == nullptr || rule == nullptr || zone[0] == '\0' || rule[0] == '\0' || strlen(zone) > 64 || strlen(rule) > 64) return;
  Extras &x = X();
  Guard guard;
  x.tzName = zone;
  x.tzRule = rule;
}
const ExtrasHooks EXTRAS_HOOKS = {extrasSubscribe, extrasMessage, extrasNetwork, extrasDue, extrasSketch, extrasFree, extrasConfig};
Extras &useExtras() {
  extrasHooks = &EXTRAS_HOOKS;
  return X();
}
bool queueEventMessage(const char *action, const char *code, const char *text) {
  if (!deviceScheme()) {
    say("Events need the device ID login (the device's Connect tab)\n");
    return false;
  }
  if (code != nullptr && !P::validEventCode(code)) {
    say("Not an event code: \"%s\" (letters, digits and _, at most 50)\n", code);
    return false;
  }
  String payload = P::eventPayload(action, code, text, currentTime());
  Extras &x = useExtras();
  bool full;
  {
    Guard guard;
    full = x.eventCount >= Extras::MAX_EVENTS;
    if (!full) x.events[x.eventCount++] = payload;
  }
  if (full) say("%u events wait already: \"%s\" not sent\n", (unsigned)Extras::MAX_EVENTS, code != nullptr ? code : action);
  return !full;
}

// -- Command values across restarts --------------------------------------------------------

void saveCommandsIfDue() {
  State &s = S();
  if (!s.commandsDirty || !s.storeReady || !s.cfg.restoreCommands) return;
  if (s.commandsSavedAt != 0 && millis() - s.commandsSavedAt < s.cfg.commandSaveMs) return;
  JsonDocument doc;
  doc["v"] = 1;
  JsonArray list = doc["c"].to<JsonArray>();
  for (size_t i = 0; i < s.rememberedCount; i++) {
    JsonObject item = list.add<JsonObject>();
    item["k"] = s.remembered[i].key;
    item["v"] = s.remembered[i].value;
    item["t"] = s.remembered[i].kind;
  }
  String json;
  serializeJson(doc, json);
  s.commandsDirty = false;
  s.commandsSavedAt = millis();
  Guard guard;
  if (!s.store->saveCommands(json)) say("Could not keep the last command values in flash\n");
}

// At begin(): the kept values wait in the inbox, so the first IoTAPS.run() hands them to the
// handlers before the board has reached the network. Retained commands then overwrite them.
void restoreCommands() {
  State &s = S();
  if (!s.storeReady || !s.cfg.restoreCommands) return;
  String json;
  if (!s.store->loadCommands(json)) return;
  JsonDocument doc;
  if (deserializeJson(doc, json.c_str(), json.length()) != DeserializationError::Ok || (doc["v"] | 0) != 1) return;
  size_t restored = 0;
  for (JsonObject item : doc["c"].as<JsonArray>()) {
    if (s.queuedCount >= s.queueSize) break;
    P::Command command;
    command.key = item["k"] | "";
    command.value = item["v"] | "";
    command.kind = item["t"] | 0;
    if (command.key.length() == 0) continue;
    s.queued[s.queuedCount++] = command;
    restored++;
  }
  if (restored > 0) say("Restored %u command value(s) from flash\n", (unsigned)restored);
}

// The stuck-network watchdog (opt-in, networkStuckMs): a network task that has not come round
// for that long is reported once per stall, and its connection is remade when it comes back.
// The board never restarts for it: the sketch keeps running either way.
void watchNetworkTask() {
  State &s = S();
  if (!s.background || s.cfg.networkStuckMs == 0 || s.inOta || s.netBeatAt == 0) return;
  unsigned long silent = millis() - s.netBeatAt;
  if (silent < s.cfg.networkStuckMs) {
    s.stuckSaid = false;
    return;
  }
  // Still stuck after as long again: only a restart frees it (1.0.2).
  if (s.stuckSaid && silent >= 2 * s.cfg.networkStuckMs && iotapsRestartAllowed()) {
    sayWarn("\nThe network task has not come round for %lu s: restarting (networkStuckMs)\n", silent / 1000);
    restartNow(PLANNED_NETWORK_STUCK);
    return;
  }
  if (s.stuckSaid) return;
  s.stuckSaid = true;
  sayWarn("\nThe network task has not come round for %lu s: its connection is remade when it is back (networkStuckMs); "
      "the sketch keeps running\n",
      silent / 1000);
  Guard guard;
  s.resetWanted = true;
}

// -- Library v1: the state, the status LED, the setup button and the serial console ----------------

const char *const STATE_NAMES[] = {"idle", "waiting for setup", "connecting to network", "connecting to IoTAPS",
                                   "running", "updating", "error"};

// The network's view of what the board does, after every network step.
uint8_t computeState() {
  State &s = S();
  if (!s.started) return IOTAPS_STATE_IDLE;
  if (s.inOta) return IOTAPS_STATE_UPDATING;
  if (s.inSetup || !s.hasConnection || s.consoleHold) return IOTAPS_STATE_WAITING_FOR_SETUP;
  if (!s.trusted || s.refused) return IOTAPS_STATE_ERROR;
  if (s.linked) return IOTAPS_STATE_RUNNING;
  return s.networkReported ? IOTAPS_STATE_CONNECTING_CLOUD : IOTAPS_STATE_CONNECTING_NETWORK;
}

// The board's LED and button (Boards.h through IoTAPSDefines), unless the sketch chose others.
void setUpStatus() {
  State &s = S();
  const IoTAPSBoardRow &row = defines.board;
  int button = s.cfg.setupPin >= 0 ? s.cfg.setupPin : s.cfg.setupButton == IOTAPS_PIN_BOARD ? row.button : s.cfg.setupButton;
  if (button >= 0) {
    s.button = button;
    pinMode(button, INPUT_PULLUP);
    s.buttonRaw = digitalRead(button) == LOW;
    s.buttonRawAt = millis();
  }
  if (!s.cfg.statusLed) return;
  s.ledPwm = defines.leds.pwm != nullptr;  // else plain on and off (other cores: PWM pins vary)
  if (s.cfg.statusLedRgb[0] >= 0 && s.cfg.statusLedRgb[1] >= 0 && s.cfg.statusLedRgb[2] >= 0) {
    s.ledKind = IOTAPS_LED_RGB_PWM;
    for (int i = 0; i < 3; i++) {
      s.ledRgb[i] = s.cfg.statusLedRgb[i];
      pinMode(s.ledRgb[i], OUTPUT);
    }
    s.led = s.ledRgb[0];
    return;
  }
  int pin = s.cfg.statusLedPin;
  uint8_t kind = s.cfg.statusLedKind;
  if (pin == IOTAPS_PIN_BOARD) {
    pin = row.led == -2 ? row.builtinLed : row.led;
    kind = row.ledKind;
  }
  if (pin < 0 || pin == s.cfg.ledPin) return;  // none, or the sketch's own LED (ledPin, "led_on")
  if (kind == IOTAPS_LED_RGB && defines.leds.rgb == nullptr) return;  // needs the ESP32 core's rgbLedWrite
  s.led = pin;
  s.ledKind = kind;
  if (kind != IOTAPS_LED_RGB) pinMode(pin, OUTPUT);
}

struct Colour {
  uint8_t r, g, b;
};

// How bright (0-255) the LED is now in this state's rhythm; `warn`: the setup button is held.
uint8_t ledLevel(uint8_t state, unsigned long now, bool pwm, bool warn) {
  if (warn) return (now / 50) % 2 == 0 ? 255 : 0;
  unsigned long t;
  switch (state) {
    case IOTAPS_STATE_WAITING_FOR_SETUP:
      return now % 2000 < 1000 ? 255 : 0;  // slow
    case IOTAPS_STATE_CONNECTING_NETWORK:
      return now % 1000 < 500 ? 255 : 0;
    case IOTAPS_STATE_CONNECTING_CLOUD:
      return now % 1000 < 250 ? 255 : 0;
    case IOTAPS_STATE_RUNNING:
      t = now % 4000;
      if (!pwm) return t < 3800 ? 255 : 0;  // on, with a short dip every 4 s
      t = t < 2000 ? t : 4000 - t;           // a slow wave between 20 % and full
      return (uint8_t)(51 + (204UL * t) / 2000);
    case IOTAPS_STATE_UPDATING:
      return now % 200 < 100 ? 255 : 0;
    case IOTAPS_STATE_ERROR:
      t = now % 1000;  // a heartbeat: two beats, then a pause
      return t < 100 || (t >= 250 && t < 350) ? 255 : 0;
    default:
      return 0;
  }
}

Colour ledColour(uint8_t state, bool warn) {
  if (warn) return {255, 160, 0};
  switch (state) {
    case IOTAPS_STATE_WAITING_FOR_SETUP:
      return {0, 0, 255};
    case IOTAPS_STATE_CONNECTING_NETWORK:
    case IOTAPS_STATE_CONNECTING_CLOUD:
      return {0, 255, 0};
    case IOTAPS_STATE_RUNNING:
      return {0, 180, 160};
    case IOTAPS_STATE_UPDATING:
      return {255, 0, 255};
    case IOTAPS_STATE_ERROR:
      return {255, 0, 0};
    default:
      return {0, 0, 0};
  }
}

void writeLed(uint8_t level, Colour colour) {
  State &s = S();
  uint32_t shown = ((uint32_t)level << 24) | ((uint32_t)colour.r << 16) | ((uint32_t)colour.g << 8) | colour.b;
  if ((long)shown == s.ledShown) return;
  s.ledShown = (long)shown;
  switch (s.ledKind) {
    case IOTAPS_LED_HIGH:
    case IOTAPS_LED_LOW: {
      bool low = s.ledKind == IOTAPS_LED_LOW;
      if (s.ledPwm) {
        defines.leds.pwm(s.led, low ? 255 - level : level);
      } else {
        digitalWrite(s.led, ((level >= 128) != low) ? HIGH : LOW);
      }
      break;
    }
    case IOTAPS_LED_RGB: {
      uint16_t scale = (uint16_t)((uint32_t)level * s.cfg.statusLedBrightness / 255);
      defines.leds.rgb(s.led, (uint8_t)(colour.r * scale / 255), (uint8_t)(colour.g * scale / 255), (uint8_t)(colour.b * scale / 255));
      break;
    }
    case IOTAPS_LED_RGB_PWM: {
      const uint8_t parts[3] = {colour.r, colour.g, colour.b};
      for (int i = 0; i < 3; i++) {
        uint8_t value = (uint8_t)((uint16_t)parts[i] * level / 255);
        if (s.cfg.statusLedRgbActiveLow) value = 255 - value;
        if (s.ledPwm) {
          defines.leds.pwm(s.ledRgb[i], value);
        } else {
          digitalWrite(s.ledRgb[i], value >= 128 ? HIGH : LOW);
        }
      }
      break;
    }
  }
}

// Identify (1.0.2): whether the LED flashes white now; the time over, it stops.
bool identifying(unsigned long now) {
  State &s = S();
  if (s.identifyAt == 0) return false;
  if (now - s.identifyAt < s.identifyFor) return true;
  s.identifyAt = 0;
  return false;
}

// Every 20 ms from run() (and from an update's download where the network runs in run()).
void ledStep() {
  State &s = S();
  if (s.led < 0) return;
  unsigned long now = millis();
  if (s.ledAt != 0 && now - s.ledAt < 20) return;
  s.ledAt = stamp(now);
  bool warn = s.buttonDown && s.buttonWarned && !s.buttonCancelled;
  if (!warn && identifying(now)) {
    writeLed((now / 100) % 2 == 0 ? 255 : 0, {255, 255, 255});  // five flashes a second
    return;
  }
  uint8_t state = s.netState;
  bool smooth = s.ledPwm || s.ledKind == IOTAPS_LED_RGB;  // an addressable LED sets its own brightness
  writeLed(ledLevel(state, now, smooth, warn), ledColour(state, warn));
}

void requestForget();

bool identify(unsigned long ms) {
  State &s = S();
  say("\nIdentify: this is %s%s\n", s.conn.username.c_str(), s.led >= 0 ? " (its status LED flashes white)" : "");
  if (s.led < 0) return false;
  s.identifyAt = stamp(millis());
  s.identifyFor = ms;
  return true;
}

// The setup button, from run(): held 5 s it warns, released then it forgets the Wi-Fi, held past
// 10 s it cancels. A pin that is down at start counts only after it was up once.
void buttonStep() {
  State &s = S();
  if (s.button < 0) return;
  unsigned long now = millis();
  bool raw = digitalRead(s.button) == LOW;
  if (raw != s.buttonRaw) {
    s.buttonRaw = raw;
    s.buttonRawAt = now;
    return;
  }
  if (now - s.buttonRawAt < 30) return;  // still bouncing
  if (!s.buttonSeenUp) {
    if (!raw) s.buttonSeenUp = true;
    return;
  }
  if (raw && !s.buttonDown) {
    s.buttonDown = true;
    s.buttonDownAt = s.buttonRawAt;
    s.buttonWarned = s.buttonCancelled = false;
    return;
  }
  if (raw) {
    unsigned long held = now - s.buttonDownAt;
    if (held >= 5000 && !s.buttonWarned) {
      s.buttonWarned = true;
      say("\nSetup button: release now to forget the Wi-Fi and restart into setup; keep holding to cancel\n");
    }
    if (held >= 10000 && !s.buttonCancelled) {
      s.buttonCancelled = true;
      say("Setup button: cancelled, the Wi-Fi stays\n");
    }
    return;
  }
  if (!s.buttonDown) return;
  s.buttonDown = false;
  if (s.buttonWarned && !s.buttonCancelled) {
    say("Setup button: forgetting the Wi-Fi and restarting into setup\n");
    requestForget();
  }
}

// Forgets the Wi-Fi: every saved network (1.0.2: all of them), and the sketch's own where the
// board can be set up from a phone (they are set aside until another Wi-Fi is flashed, so setup
// opens at boot and the networks set up next are the only ones).
void forgetWifi() {
  State &s = S();
  if (!s.storeReady) return;
  loadSavedWifi();
  bool fromPhone = s.plat->setupPortal() != nullptr || s.plat->bleSetupPortal() != nullptr;
  s.savedWifi.clear();
  s.savedWifi.aside = s.sketchWifiCount > 0 && fromPhone;
  saveSavedWifi();
}

// -- The serial console ------------------------------------------------------------------------

const size_t MAX_COMMAND_LINE = 128;
const char *const BUILT_INS[] = {"help", "status", "wifi", "forget-wifi", "restart", "version", "datastreams"};

// Where a command's answer goes: the port it came from.
Print &consoleOut() {
  State &s = S();
  return s.console != nullptr ? (Print &)*s.console : (Print &)Serial;
}

// A line typed in the serial monitor (not IOTAPS:): waits for the sketch's step, one at a time.
void queueConsoleLine(const String &line) {
  State &s = S();
  if (!s.cfg.console || defines.console == nullptr || line.length() == 0) return;
  if (line.length() > MAX_COMMAND_LINE) {
    consoleOut().println(TEXT("IoTAPS console: a command is 128 characters at most"));
    return;
  }
  Guard guard;
  if (s.consoleDue) return;
  s.consoleLine = line;
  s.consoleDue = true;
}

// Boards without the USB setup (it reads the port there) read the serial port in run().
void serviceSketchSerial() {
#if !defined(IOTAPS_LINUX)
  State &s = S();
  if (s.console != nullptr || !s.cfg.console || defines.console == nullptr) return;
  for (int budget = 64; budget > 0 && Serial.available() > 0; budget--) {
    char c = (char)Serial.read();
    if (c != '\n') {
      if (s.sketchSerialLine.length() <= MAX_COMMAND_LINE) s.sketchSerialLine += c;
      continue;
    }
    s.sketchSerialLine.trim();
    queueConsoleLine(s.sketchSerialLine);
    s.sketchSerialLine = "";
  }
#endif
}

String duration(unsigned long ms) {
  unsigned long seconds = ms / 1000;
  if (seconds < 60) return String(seconds) + " s";
  unsigned long minutes = seconds / 60;
  if (minutes < 60) return String(minutes) + " min";
  unsigned long hours = minutes / 60;
  if (hours < 24) return String(hours) + " h " + String(minutes % 60) + " min";
  return String(hours / 24) + " d " + String(hours % 24) + " h";
}

void printValues(Print &out, const char *title, JsonObjectConst values) {
  out.print(title);
  if (values.isNull() || values.size() == 0) {
    out.println(TEXT(" none"));
    return;
  }
  out.println();
  for (JsonPairConst item : values) {
    out.print(TEXT("  "));
    out.print(item.key().c_str());
    out.print(TEXT(" = "));
    if (item.value().is<const char *>()) {
      out.println(item.value().as<const char *>());
    } else {
      String text;
      serializeJson(item.value(), text);
      out.println(text);
    }
  }
}

// The built-in commands (true: the line was one of them).
bool runBuiltIn(const String &line) {
  State &s = S();
  Print &out = consoleOut();
  int space = line.indexOf(' ');
  String name = space < 0 ? line : line.substring(0, space);
  if (name == "help") {
    out.println(TEXT("IoTAPS console: help, status, wifi, forget-wifi, restart, version, datastreams"));
    for (uint8_t i = 0; i < s.commandCount; i++) {
      out.print(TEXT("  "));
      out.print(s.commands[i].name);
      if (s.commands[i].help[0] != '\0') {
        out.print(TEXT(": "));
        out.print(s.commands[i].help);
      }
      out.println();
    }
    return true;
  }
  if (name == "status") {
    out.print(TEXT("state: "));
    out.println(STATE_NAMES[s.netState < 7 ? s.netState : 0]);
    out.print(TEXT("network: "));
    out.print(s.net != nullptr ? s.net->kind() : "none");
    if (s.net != nullptr && s.networkReported) {
      String about = s.net->describe();
      if (about.length() > 0) {
        out.print(TEXT(", "));
        out.print(about);
      }
    } else {
      out.print(TEXT(", not up"));
    }
    out.println();
    out.print(TEXT("IoTAPS: "));
    if (s.linked) {
      out.print(TEXT("connected to "));
      out.print(s.conn.host);
      out.print(TEXT(":"));
      out.print(s.conn.port);
      out.print(TEXT(" for "));
      out.print(duration(millis() - s.linkedAt));
    } else {
      out.print(TEXT("not connected"));
    }
    out.print(TEXT(", "));
    out.print(s.links > 0 ? s.links - 1 : 0);
    out.println(TEXT(" reconnects"));
    out.print(TEXT("uptime: "));
    out.print(duration(millis()));
    long heap = s.plat != nullptr ? s.plat->freeHeap() : -1;
    if (heap >= 0) {
      out.print(TEXT(", free memory "));
      out.print(heap);
      out.print(TEXT(" bytes"));
    }
    out.println();
    out.print(TEXT("device: "));
    out.print(s.conn.clientId);
    if (s.conn.name.length() > 0) {
      out.print(TEXT(" ("));
      out.print(s.conn.name);
      out.print(TEXT(")"));
    }
    out.println();
    return true;
  }
  if (name == "wifi") {
    if (s.net == nullptr || !s.net->needsSsid()) {
      out.print(TEXT("This board's network is "));
      out.print(s.net != nullptr ? s.net->kind() : "none");
      out.println(TEXT(": no Wi-Fi"));
      return true;
    }
    int8_t inUse = s.wifiList.find(s.conn.wifiSsid);
    if (s.conn.wifiSsid.length() == 0) {
      out.print(TEXT("Wi-Fi: none yet"));
    } else {
      out.print(TEXT("Wi-Fi: \""));
      out.print(s.conn.wifiSsid);
      out.print(inUse >= 0 && s.wifiList.saved[inUse] ? "\" (saved by Wi-Fi setup)" : "\" (from the sketch)");
    }
    out.print(s.networkReported ? ", up" : ", down");
    if (s.inSetup) out.print(s.portal != nullptr ? ", setup open (hotspot)" : ", setup open");
    out.println();
    if (s.networkReported) out.println(s.net->describe());
    // 1.0.2: the other networks the board may join, in the order it tries them after a restart.
    bool others = false;
    for (uint8_t i = 0; i < s.wifiList.count; i++) {
      if ((int8_t)i == inUse) continue;
      out.print(others ? TEXT(", \"") : TEXT("Also: \""));
      out.print(s.wifiList.at[i]->ssid);
      out.print(s.wifiList.saved[i] ? TEXT("\" (saved)") : TEXT("\" (from the sketch)"));
      others = true;
    }
    if (others) out.println();
    return true;
  }
  if (name == "forget-wifi") {
    out.println(TEXT("Forgetting the Wi-Fi and restarting into setup"));
    requestForget();
    return true;
  }
  if (name == "restart") {
    out.println(TEXT("Restarting"));
    IoTAPS.restart();
    return true;
  }
  if (name == "version") {
    out.print(TEXT("IoTAPS Library v" IOTAPS_VERSION " | firmware "));
    out.print(s.cfg.firmware);
    out.print(TEXT(" | chip "));
    out.print(s.plat != nullptr ? s.plat->chip() : "?");
    if (hasText(defines.templateId)) {
      out.print(TEXT(" | device type "));
      out.print(defines.templateId);
    }
    out.println();
    return true;
  }
  if (name == "datastreams") {
    JsonDocument commands;
    JsonObject received = commands.to<JsonObject>();
    for (size_t i = 0; i < s.rememberedCount; i++) received[s.remembered[i].key] = s.remembered[i].value;
    {
      Guard guard;
      printValues(out, "Written by the sketch:", s.written.as<JsonObjectConst>());
    }
    printValues(out, "Commands received:", received);
    return true;
  }
  return false;
}

// One typed command, in the sketch's step: the sketch's own, else a built-in one.
void runConsole() {
  State &s = S();
  String line;
  {
    Guard guard;
    if (!s.consoleDue) return;
    line = s.consoleLine;
    s.consoleLine = "";
    s.consoleDue = false;
  }
  int space = line.indexOf(' ');
  String name = space < 0 ? line : line.substring(0, space);
  String args = space < 0 ? String() : line.substring(space + 1);
  args.trim();
  for (uint8_t i = 0; i < s.commandCount; i++) {
    if (name == s.commands[i].name) {
      s.commands[i].handler(args);
      return;
    }
  }
  if (defines.console != nullptr && defines.console(line)) return;
  Print &out = consoleOut();
  out.print(TEXT("Unknown command \""));
  out.print(name);
  out.println(TEXT("\": type help"));
}

// The sketch's step: what arrived runs here, in loop(). Never waits for the network.
void sketchStep() {
  State &s = S();
  uint8_t connected = 0, disconnected = 0;
  size_t count = 0;
  {
    Guard guard;
    connected = s.connectedEvents;
    disconnected = s.disconnectedEvents;
    s.connectedEvents = s.disconnectedEvents = 0;
    count = s.queuedCount;
    for (size_t i = 0; i < count; i++) s.dispatching[i] = s.queued[i];
    s.queuedCount = 0;
  }
  // A connection that was lost before its handlers ran still gets both, in order.
  for (uint8_t i = 0; i < connected || i < disconnected; i++) {
    if (i < connected) fireEvent(IoTAPSEventRegistrar::Connected);
    if (i < disconnected) fireEvent(IoTAPSEventRegistrar::Disconnected);
  }
  if (extrasHooks != nullptr) extrasHooks->sketch();
  for (size_t i = 0; i < count; i++) {
    remember(s.dispatching[i]);
    dispatch(s.dispatching[i]);
  }
  saveCommandsIfDue();
  watchNetworkTask();
  uint8_t state = s.netState;
  if (state != s.heardState) {
    s.heardState = state;
    if (s.stateHandler) s.stateHandler((IoTAPSState)state);
  }
  buttonStep();
  ledStep();
  serviceSketchSerial();
  runConsole();
}

// -- Telemetry ------------------------------------------------------------------------------

void addValue(JsonObject target, const char *key, const IoTAPSValue &value) {
  switch (value.kind()) {
    case IoTAPSValue::Boolean:
      P::putBool(target, key, value.integer() != 0);
      break;
    case IoTAPSValue::Integer:
      P::putInteger(target, key, value.integer());
      break;
    case IoTAPSValue::Decimal:
      P::putDecimal(target, key, value.decimal());
      break;
    case IoTAPSValue::Text:
      P::putText(target, key, value.text());
      break;
  }
}

unsigned long sendEveryMs() {
  State &s = S();
  return s.cfg.cloudInterval && s.cloudEveryMs > 0 ? s.cloudEveryMs : s.cfg.publishIntervalMs;
}

unsigned long healthEveryMs() {
  State &s = S();
  return s.cfg.cloudInterval && s.cloudHealthMs > 0 ? s.cloudHealthMs : BOARD_EVERY_MS;
}

// The device's intervals from IoTAPS: {"telemetry": {"every_s": 30, "health_every_s": 60}} in
// the retained .../config. Ranges as the platform's (2-3600 s, 10-3600 s).
void applyCloudDefaults(JsonObjectConst defaults);
void readStoreSetting(JsonObjectConst store);
void readTelemetrySettings(const char *payload, size_t length) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, length) != DeserializationError::Ok) return;
  applyCloudDefaults(doc["defaults"]);
  readStoreSetting(doc["store"]);
  // {"log": {"level": "info"}}: the device's remote log level.
  const char *level = doc["log"]["level"] | (const char *)nullptr;
  if (level != nullptr) {
    static const char *const NAMES[] = {"off", "error", "warn", "info", "debug"};
    for (int8_t i = 0; i < 5; i++) {
      if (strcmp(level, NAMES[i]) == 0) S().cloudLogLevel = i;
    }
  }
  // The time zone (IoTAPS.localTime()), read only by a sketch that uses it.
  if (extrasHooks != nullptr) extrasHooks->config(doc);
  JsonObject telemetry = doc["telemetry"];
  if (telemetry.isNull()) return;
  State &s = S();
  long every = telemetry["every_s"] | 0L, health = telemetry["health_every_s"] | 0L;
  if (every >= 2 && every <= 3600) s.cloudEveryMs = (unsigned long)every * 1000UL;
  if (health >= 10 && health <= 3600) s.cloudHealthMs = (unsigned long)health * 1000UL;
}

// Platform defaults in the retained .../config topic:
// {"defaults": {"heartbeat_s": 60, "keepalive_s": 30, "offline_restart_s": 0,
// "network_stuck_s": 0, "report_network_ids": false, "failover_s": 60, "failback_s": 300}}.
// IoTAPS sends only what differs from IoTAPSConfig's own values (and network_stuck_s always:
// earlier builds assumed 120), so a key left out means that value again. A setting the sketch
// changed from IoTAPSConfig's value keeps the sketch's.
// The settings in seconds: key, lowest, highest (0 too when `never`), IoTAPSConfig's value, and
// the field's unit (1: seconds, 1000: milliseconds). Bit i of State::sketchOwns is entry i.
struct CloudSetting {
  const char *key;
  uint32_t low, high, library;
  uint16_t unit;
  bool never;
};
const CloudSetting CLOUD_SETTINGS[] = {
    {"heartbeat_s", 10, 3600, 120, 1, false},
    {"keepalive_s", 5, BROKER_MAX_KEEPALIVE_S, LIBRARY_KEEPALIVE_S, 1, false},
    {"offline_restart_s", 60, 604800, 0, 1000, true}, {"network_stuck_s", 30, 3600, 0, 1000, true},
    {"failover_s", 10, 3600, 60, 1000, false},        {"failback_s", 60, 86400, 300, 1000, false},
};
const uint8_t CLOUD_COUNT = sizeof(CLOUD_SETTINGS) / sizeof(CLOUD_SETTINGS[0]);
const uint8_t OWNS_NETWORK_IDS = 1 << CLOUD_COUNT;
// The fields of CLOUD_SETTINGS, in their own units.
void cloudFields(const IoTAPSConfig &c, uint32_t out[]) {
  out[0] = c.heartbeatSeconds;
  out[1] = c.keepAliveSeconds;
  out[2] = c.offlineRestartMs;
  out[3] = c.networkStuckMs;
  out[4] = c.failoverMs;
  out[5] = c.failbackMs;
}
uint8_t sketchOwns(const IoTAPSConfig &config) {
  uint32_t fields[CLOUD_COUNT];
  cloudFields(config, fields);
  uint8_t owns = config.reportNetworkIds ? OWNS_NETWORK_IDS : 0;
  for (uint8_t i = 0; i < CLOUD_COUNT; i++) {
    if (fields[i] != CLOUD_SETTINGS[i].library * CLOUD_SETTINGS[i].unit) owns |= 1 << i;
  }
  return owns;
}
// Runs in the network's turn (onMessage), like everything that reads these fields but the
// stuck-network watchdog, whose 32-bit read needs no lock.
void applyCloudDefaults(JsonObjectConst defaults) {
  State &s = S();
  uint32_t fields[CLOUD_COUNT];
  cloudFields(s.cfg, fields);
  for (uint8_t i = 0; i < CLOUD_COUNT; i++) {
    if (s.sketchOwns & (1 << i)) continue;
    const CloudSetting &setting = CLOUD_SETTINGS[i];
    JsonVariantConst value = defaults[setting.key];
    long seconds = value.is<long>() ? value.as<long>() : -1;
    bool valid = (setting.never && seconds == 0) || (seconds >= (long)setting.low && seconds <= (long)setting.high);
    fields[i] = (valid ? (uint32_t)seconds : setting.library) * setting.unit;
  }
  uint16_t beat = P::clampHeartbeat((uint16_t)fields[0]);
  if (beat != s.heartbeatSeconds) {
    s.cfg.heartbeatSeconds = beat;
    s.heartbeatSeconds = beat;
    s.lastStatusAt = millis() - (unsigned long)beat * 1000UL;  // "online" with it, now
  }
  s.pendingKeepAlive = fields[1] != s.cfg.keepAliveSeconds ? (uint16_t)fields[1] : 0;  // from the next connection
  s.cfg.offlineRestartMs = fields[2];
  s.cfg.networkStuckMs = fields[3];
  s.cfg.failoverMs = fields[4];
  s.cfg.failbackMs = fields[5];
  if (!(s.sketchOwns & OWNS_NETWORK_IDS)) s.cfg.reportNetworkIds = defaults["report_network_ids"] | false;
  if (s.multi != nullptr && s.net == s.multi) s.multi->setTimes(s.cfg.failoverMs, s.cfg.failbackMs);
}
// A keepalive from IoTAPS applies to the next connection: the broker holds this one to the old.
// In the network's turn, as applyCloudDefaults.
void applyPendingKeepAlive() {
  State &s = S();
  uint16_t keep = s.pendingKeepAlive;
  s.pendingKeepAlive = 0;
  if (keep == 0 || keep == s.cfg.keepAliveSeconds) return;
  s.cfg.keepAliveSeconds = keep;
  if (s.cfg.linkTimeoutMs < 0) s.linkTimeoutMs = (unsigned long)keep * 1500UL + 3UL * s.cfg.replyTimeoutMs;
  s.mqtt->setOptions(keep, s.cfg.replyTimeoutMs);
}
void putIfKnown(JsonObject values, const char *key, long value) {
  if (value >= 0) values[key] = value;
}

void putIfKnown(JsonObject values, const char *key, float value, int decimals) {
  if (isnan(value) || isinf(value)) return;
  P::putDecimal(values, key, roundf(value * powf(10, (float)decimals)) / powf(10, (float)decimals));
}

// The board's own metrics, with each envelope that carries them; what a board cannot
// measure is left out. The names are the platform's contract (contracts/system_metrics.py).
void addBoardMetrics(JsonObject values) {
  State &s = S();
  unsigned long now = millis();
  values["uptime_s"] = now / 1000;
  putIfKnown(values, "free_heap_bytes", s.plat->freeHeap());
  putIfKnown(values, "min_free_heap_bytes", s.plat->minFreeHeap());
  putIfKnown(values, "heap_max_block_bytes", s.plat->largestBlock());
  putIfKnown(values, "cpu_mhz", s.plat->cpuMhz());
  putIfKnown(values, "cpu_load_pct", s.plat->cpuLoadPct(), 0);
  putIfKnown(values, "chip_temp_c", s.plat->chipTempC(), 1);
  unsigned long window = now - s.runCountAt;
  if (s.runCountAt != 0 && window >= 1000) {
    unsigned long calls = s.runCalls;
    putIfKnown(values, "loop_hz", (float)calls * 1000.0f / (float)window, 0);
  }
  s.runCalls = 0;
  s.runCountAt = now;
  values["reconnects"] = s.links > 0 ? s.links - 1 : 0;
  values["net_switches"] = s.netSwitches;
  if (s.bootCount > 0) {
    values["boot_count"] = s.bootCount;
    // Unplanned restarts by kind, since the store was made, and the crash restarts in a row before
    // this start, each soon after starting (1.0.2; 0 once this run is past that).
    values["resets_watchdog"] = s.resetsWatchdog;
    values["resets_panic"] = s.resetsPanic;
    values["resets_brownout"] = s.resetsBrownout;
    values["crash_loop"] = s.crashLoop;
  }
  values["offline_s"] = (s.offlineTotalMs + (s.linked ? 0 : now - s.offlineSince)) / 1000;
  if (s.net != nullptr) s.net->addMetrics(values);
  if (s.cfg.ledPin >= 0) values["led_on"] = (bool)s.boardLedOn;
  s.lastBoardAt = now;
}

// What the board is, and the link it uses: sent with the attributes, and again when it changes.
void systemAttributes(JsonObject out) {
  State &s = S();
  long flash = s.plat->flashSize();
  if (flash >= 0) out["flash_bytes"] = flash;
  long psram = s.plat->psramSize();
  if (psram >= 0) out["psram_bytes"] = psram;
  // What the board follows, so the console can confirm a change of "Send every".
  P::putDecimal(out, "telemetry_every_s", (double)sendEveryMs() / 1000.0);
  out["health_every_s"] = healthEveryMs() / 1000UL;
  out["telemetry_by"] = s.cfg.cloudInterval && s.cloudEveryMs > 0 ? "cloud" : "sketch";
  if (s.offline.storing()) out["store_kb"] = (unsigned long)(s.offline.limit() / 1024);
  // What the board trusts the broker with, and the last day that trust verifies it (1.0.2).
  if (s.trustKind != nullptr) {
    out["tls_trust"] = s.trustKind;
    const char *until = s.bundleInUse ? (const char *)s.bundleExpires : trustExpires(s.trustKind);
    if (until != nullptr && until[0] != '\0') out["tls_trust_expires"] = until;
  }
  // The trust bundle from IoTAPS kept in flash, in use or not (1.0.2).
  if (TAKES_TRUST_BUNDLES && s.bundleVersion > 0) out["tls_trust_bundle"] = s.bundleVersion;
  // Lowered after brownout restarts in a row (1.0.2): the most the Wi-Fi sends with, in dBm; 0 once
  // IoTAPS restored the full power in this run (the platform keeps the last value it was sent).
  if (s.txLimited) {
    out["wifi_tx_power"] = TX_STEPS_DBM[s.txStep - 1];
  } else if (s.txRestored) {
    out["wifi_tx_power"] = 0;
  }
  if (s.net == nullptr) return;
  out["net_type"] = s.net->kind();
  s.net->addDetails(out, s.cfg.reportNetworkIds);
  if (s.cfg.reportNetworkIds) {
    String ip = s.net->ip(), mac = s.net->mac();
    if (ip.length() > 0) out["ip"] = ip;
    if (mac.length() > 0) out["mac"] = mac;
  }
}

bool systemAttributesChanged() {
  JsonDocument doc;
  systemAttributes(doc.to<JsonObject>());
  String now;
  serializeJson(doc, now);
  return now != S().lastSystemAttrs;
}

void builtInAttributes(JsonObject out) {
  State &s = S();
  {
    JsonDocument doc;
    systemAttributes(doc.to<JsonObject>());
    s.lastSystemAttrs = "";
    serializeJson(doc, s.lastSystemAttrs);
    for (JsonPair item : doc.as<JsonObject>()) out[item.key()] = item.value();
  }
  out["firmware"] = s.cfg.firmware;
  out["fw_features"] = features();
  out["iotaps_sdk"] = IOTAPS_VERSION;
  out["chip"] = s.plat->chip();  // the board family: esp32, esp8266, rp2040, samd21...
  out["reset_reason"] = s.plat->resetReason();  // why the board last started
  if (s.recordKept) {
    // Where and when, from the breadcrumb (1.0.2): "unknown" after a power cut.
    out["last_reset_step"] = s.lastResetKnown ? resetStepName(s.lastResetStep) : "unknown";
    out["last_reset_uptime_s"] = s.lastResetUptimeS;
    out["last_reset_heap"] = s.lastResetHeap;
    out["last_reset_planned"] = plannedName(s.lastResetPlanned);
  }
  out["heartbeat_s"] = String(s.heartbeatSeconds);
  out["keepalive_s"] = String(s.cfg.keepAliveSeconds);
  // The device type the firmware was built for (IOTAPS_TEMPLATE_ID, Library v1): the console
  // warns when the device's own type differs.
  if (hasText(defines.templateId)) out["template_id"] = P::cleanText(defines.templateId, 64);
}

// The envelope's size on the wire; fits() is what one MQTT packet can carry.
size_t envelopeLength(JsonObjectConst values, JsonObjectConst attributes) {
  State &s = S();
  JsonDocument doc;
  P::EnvelopeHeader header = {s.bootId, s.sequence + 1, currentTime()};
  P::buildEnvelope(doc, header, values, attributes);
  return measureJson(doc);
}

size_t budget() {
  State &s = S();
  size_t buffer = s.mqtt->bufferSize();
  size_t used = s.conn.topic.length() + MQTT_OVERHEAD;
  return buffer > used ? buffer - used : 0;
}

bool fits(JsonObjectConst values, JsonObjectConst attributes) {
  return values.size() <= P::MAX_METRICS && (attributes.isNull() || attributes.size() <= P::MAX_ATTRIBUTES) &&
         envelopeLength(values, attributes) <= budget();
}

bool sendEnvelope(JsonObjectConst values, JsonObjectConst attributes) {
  State &s = S();
  s.sequence++;
  JsonDocument doc;
  P::EnvelopeHeader header = {s.bootId, s.sequence, currentTime()};
  P::buildEnvelope(doc, header, values, attributes);
  String payload;
  serializeJson(doc, payload);
  // QoS 1: publish() returns true once the broker has acknowledged the message.
  // A late acknowledgement is retried on the same TLS session.
  if (publishMessage(s.conn.topic.c_str(), payload.c_str(), payload.length(), false, 1)) {
    say("#%lu sent (%u values), acknowledged by the broker\n", s.sequence, (unsigned)values.size());
    return true;
  }
  sayWarn("#%lu not acknowledged (error %d); its values are sent again\n", s.sequence, s.mqtt->lastError());
  return false;
}

// Sends the queued values: as many envelopes as the MQTT buffer needs, each measured with
// everything in it (attributes included), the attributes first. The outbox is taken out under
// the lock and sent without it, so virtualWrite() never waits for the broker. Values that did
// not reach the broker go back unless newer ones replaced them meanwhile; a value too large
// for any envelope is dropped with a message instead of blocking the queue.
void publishAll(bool force) {
  State &s = S();
  if (s.mqtt == nullptr || !s.mqtt->connected()) return;
  bool boardDue = s.lastBoardAt == 0 || millis() - s.lastBoardAt >= healthEveryMs();
  JsonDocument itemsDoc, attrsDoc, takenDoc, takenAttrsDoc;
  JsonObject items = itemsDoc.to<JsonObject>();
  JsonObject attrs = attrsDoc.to<JsonObject>();
  bool attributesDue = false;
  {
    // Only copies under the lock: reading the board (a modem's signal) happens after.
    Guard guard;
    JsonObject all = s.metrics.as<JsonObject>();
    bool anything = (!all.isNull() && all.size() > 0) || s.attributesDue || boardDue;
    if (!anything) return;
    if (!force && !boardDue && !s.urgent && s.everPublished && millis() - s.lastPublish < sendEveryMs()) return;
    s.urgent = false;
    attributesDue = s.attributesDue;
    takenDoc.set(s.metrics);
    if (attributesDue) takenAttrsDoc.set(s.attributes);
    s.metrics.clear();
    s.attributes.clear();
    s.attributesDue = false;
  }
  // A changed link (a new IP, another access point) is sent with the board metrics.
  if (boardDue && !attributesDue && systemAttributesChanged()) attributesDue = true;
  if (boardDue || attributesDue) addBoardMetrics(items);
  for (JsonPair item : takenDoc.as<JsonObject>()) items[item.key()] = item.value();
  if (attributesDue) {
    builtInAttributes(attrs);
    size_t room = P::MAX_ATTRIBUTES * 4;  // several envelopes may carry them
    for (JsonPair item : takenAttrsDoc.as<JsonObject>()) {
      if (attrs.size() >= room) break;
      attrs[item.key()] = item.value();
    }
  }
  s.lastPublish = millis();
  s.everPublished = true;

  JsonDocument keepDoc;
  JsonObject keep = keepDoc.to<JsonObject>();
  bool attributesSent = true;
  bool failed = false;
  JsonObject::iterator next = items.begin();
  JsonObject::iterator nextAttr = attrs.begin();
  while (!failed && (next != items.end() || nextAttr != attrs.end())) {
    JsonDocument valuesDoc, outAttrsDoc;
    JsonObject values = valuesDoc.to<JsonObject>();
    JsonObject outAttrs;
    // The first metric: an envelope needs one. Attributes alone travel with uptime_s.
    while (next != items.end() && values.size() == 0) {
      values[next->key()] = next->value();
      if (!fits(values, JsonObjectConst())) {
        say("\"%s\" is too large for one message (%u bytes available): dropped\n", next->key().c_str(),
            (unsigned)budget());
        values.remove(next->key());
      }
      ++next;
    }
    if (values.size() == 0) {
      if (nextAttr == attrs.end()) break;
      values["uptime_s"] = millis() / 1000;
    }
    if (nextAttr != attrs.end()) {
      outAttrs = outAttrsDoc.to<JsonObject>();
      while (nextAttr != attrs.end()) {
        outAttrs[nextAttr->key()] = nextAttr->value();
        if (!fits(values, outAttrs)) {
          outAttrs.remove(nextAttr->key());
          if (outAttrs.size() == 0) {
            say("The attribute \"%s\" does not fit a message: dropped\n", nextAttr->key().c_str());
            ++nextAttr;
            continue;
          }
          break;
        }
        ++nextAttr;
      }
      if (outAttrs.size() == 0) outAttrs = JsonObject();
    }
    while (next != items.end()) {
      values[next->key()] = next->value();
      if (!fits(values, outAttrs)) {
        values.remove(next->key());
        break;
      }
      ++next;
    }
    if (!sendEnvelope(values, outAttrs)) {
      failed = true;
      if (!outAttrs.isNull()) attributesSent = false;
      for (JsonPair item : values) keep[item.key()] = item.value();
    }
  }
  // What was never tried waits too.
  for (; next != items.end(); ++next) keep[next->key()] = next->value();
  if (nextAttr != attrs.end()) attributesSent = false;
  // Board metrics are fresh every time: they are not kept for a retry.
  static const char *const BOARD_KEYS[] = {"uptime_s", "free_heap_bytes", "wifi_rssi_dbm", "wifi_signal_pct",
                                           "cell_csq", "cell_signal_pct", "eth_link_up", "led_on"};
  for (const char *key : BOARD_KEYS) {
    if (takenDoc[key].isNull()) keep.remove(key);  // unless the sketch wrote it itself
  }
  Guard guard;
  JsonObject all = s.metrics.as<JsonObject>();
  if (keep.size() > 0) {
    if (all.isNull()) all = s.metrics.to<JsonObject>();
    for (JsonPair item : keep) {
      if (all[item.key()].isNull() && all.size() < MAX_WAITING_KEYS) all[item.key()] = item.value();
    }
  }
  if (attributesDue && !attributesSent) {
    // The attributes go out again with the next envelope; newer ones written meanwhile win.
    JsonObject pending = s.attributes.as<JsonObject>();
    if (pending.isNull()) pending = s.attributes.to<JsonObject>();
    for (JsonPair item : attrs) {
      if (pending[item.key()].isNull()) pending[item.key()] = item.value();
    }
    s.attributesDue = true;
  }
}

// -- Trust bundles from IoTAPS (1.0.2) ---------------------------------------------------------
//
// IoTAPS keeps one signed bundle of roots for its broker's certificate retained on P::TRUST_TOPIC.
// A board that takes them (S().trustUpdates) checks the manifest's signature with the platform's
// keys, gathers the PEM's slices, checks their SHA-256, keeps the bundle in flash and uses it from
// the next connection on, before the roots it was given. Three certificate failures in a row with
// the trust in use change to the other one, so a bad bundle cannot keep the board away, and a
// bundle still helps once the board's own roots have ended. An ended bundle is not used.

bool isTlsCertError(int code, const char *text);
const uint8_t TRUST_SWITCH_FAILURES = 3;

// Whether today (UTC) is after `lastDay` (YYYY-MM-DD); false while the clock is not known.
bool endedBefore(const char *lastDay) {
  time_t now = currentTime();
  if (now < P::CLOCK_VALID_AFTER || lastDay == nullptr || lastDay[0] == '\0') return false;
  char today[24];
  P::formatUtc(now, today, sizeof(today));
  today[10] = '\0';
  return strcmp(today, lastDay) > 0;
}

// What the TLS checks the broker with from now on: the bundle kept, or the roots the board was
// given (rootCa, the console's setup, the library's). False when the network cannot use them.
bool useTrust(bool bundle) {
  State &s = S();
  bundle = TAKES_TRUST_BUNDLES && bundle;
  s.net->trustMode(bundle ? (uint8_t)IOTAPS_TRUST_BUNDLE : s.cfg.tlsTrust);
  bool ok = s.net->trust(bundle ? s.bundlePem.c_str() : s.conn.caPem.c_str());
  s.bundleInUse = bundle && ok;
  s.trustCertFailures = 0;
  if (ok) sayTrust();
  return ok;
}

// The bundle kept in flash, at begin(): {"version","expires","pem"}.
void loadTrustBundle() {
  State &s = S();
  String json;
  if (!s.store->loadTrust(json)) return;
  JsonDocument doc;
  size_t length = json.length();  // an lvalue, as everywhere: one instantiation of the JSON reader
  if (deserializeJson(doc, json.c_str(), length) != DeserializationError::Ok) return;
  long version = doc["version"] | 0L;
  const char *pem = doc["pem"] | "";
  if (version < 1 || strstr(pem, "-----BEGIN CERTIFICATE-----") == nullptr) return;
  s.bundleVersion = version;
  snprintf(s.bundleExpires, sizeof(s.bundleExpires), "%s", (const char *)(doc["expires"] | ""));
  s.bundlePem = pem;
}

// Before each connection: a bundle that ended gives way to the board's own roots.
void chooseTrust() {
  State &s = S();
  if (!TAKES_TRUST_BUNDLES || !s.bundleInUse || !endedBefore(s.bundleExpires)) return;
  sayWarn("Trust bundle %ld from IoTAPS ended on %s: using the board's own roots\n", s.bundleVersion, s.bundleExpires);
  useTrust(false);
}

// After a failed connection: the broker's certificate failed TRUST_SWITCH_FAILURES times in a row
// with the trust in use, so the other one gets its turn.
void countTrustFailure() {
  State &s = S();
  if (!TAKES_TRUST_BUNDLES || s.bundleVersion == 0 || s.mqtt->failure() != MqttSession::NetworkFailed) return;
  char text[96] = {0};
  int code = s.net->tlsError(text, sizeof(text));
  if (code == 0 || !isTlsCertError(code, text)) return;
  if (++s.trustCertFailures < TRUST_SWITCH_FAILURES) return;
  s.trustCertFailures = 0;
  bool toBundle = !s.bundleInUse;
  if (toBundle && endedBefore(s.bundleExpires)) return;
  sayWarn("The broker's certificate failed %u times in a row with %s: trying %s\n", (unsigned)TRUST_SWITCH_FAILURES,
          toBundle ? "the board's own roots" : "the trust bundle from IoTAPS",
          toBundle ? "the trust bundle from IoTAPS" : "the board's own roots");
  if (!useTrust(toBundle) && toBundle) useTrust(false);
}

void dropTrustPending() {
  State &s = S();
  free(s.trustBuffer);
  s.trustBuffer = nullptr;
  s.trustGot = 0;
  s.trustPartsWanted = false;
  s.pendingVersion = 0;
}

void refuseTrustBundle(long version, const String &why) {
  S().trustRefusedVersion = version;
  sayWarn("Refused trust bundle %ld from IoTAPS: %s\n", version, why.c_str());
  dropTrustPending();
}

void onTrustManifest(const char *payload, size_t length) {
  State &s = S();
  P::TrustManifest manifest;
  String why;
  if (!P::parseTrustManifest(payload, length, manifest, why)) {
    if (why.length() > 0) sayWarn("Ignored a trust bundle from IoTAPS: %s\n", why.c_str());
    return;
  }
  // Kept already, refused once, or arriving now.
  if (manifest.version <= s.bundleVersion || manifest.version == s.trustRefusedVersion) return;
  if (s.trustBuffer != nullptr && s.pendingVersion == manifest.version) return;
  String refusal = trustRefusal(manifest);
  if (refusal.length() == 0 && endedBefore(manifest.expires)) {
    refusal = IOTAPS_FLASH_TEXT("it ended on ");
    refusal += manifest.expires;
  }
  if (refusal.length() > 0) {
    refuseTrustBundle(manifest.version, refusal);
    return;
  }
  dropTrustPending();
  s.trustBuffer = (char *)malloc(manifest.size + 1);
  if (s.trustBuffer == nullptr) {
    sayWarn("No memory for trust bundle %ld (%u B): retrying at the next connection\n",
            manifest.version, (unsigned)manifest.size);
    return;
  }
  s.pendingVersion = manifest.version;
  s.pendingSize = manifest.size;
  s.pendingParts = manifest.parts;
  memcpy(s.pendingSha, manifest.sha256, sizeof(s.pendingSha));
  memcpy(s.pendingExpires, manifest.expires, sizeof(s.pendingExpires));
  s.trustPartsWanted = true;  // trustStep() subscribes to the slices
  say("IoTAPS sent trust bundle %ld (valid until %s): receiving it\n", manifest.version, s.pendingExpires);
}

// All the slices came: the PEM must have the manifest's SHA-256. Then it is kept in flash and
// used from the next connection.
void keepTrustBundle() {
  State &s = S();
  long version = s.pendingVersion;
  s.trustBuffer[s.pendingSize] = '\0';
  Sha256 sha;
  sha.update((const uint8_t *)s.trustBuffer, s.pendingSize);
  char hex[65];
  sha.finishHex(hex);
  if (strcmp(s.pendingSha, hex) != 0) {
    refuseTrustBundle(version, IOTAPS_FLASH_TEXT("its PEM does not match the manifest's SHA-256"));
    return;
  }
  if (strstr(s.trustBuffer, "-----BEGIN CERTIFICATE-----") == nullptr) {
    refuseTrustBundle(version, IOTAPS_FLASH_TEXT("it holds no certificate"));
    return;
  }
  String json;
  {
    JsonDocument doc;
    doc["version"] = version;
    doc["expires"] = (const char *)s.pendingExpires;
    doc["pem"] = (const char *)s.trustBuffer;
    serializeJson(doc, json);
  }
  if (!s.store->saveTrust(json)) {
    refuseTrustBundle(version, IOTAPS_FLASH_TEXT("there is no room to keep it in flash"));
    return;
  }
  s.bundleVersion = version;
  memcpy(s.bundleExpires, s.pendingExpires, sizeof(s.bundleExpires));
  s.bundlePem = s.trustBuffer;
  dropTrustPending();
  say("Kept trust bundle %ld from IoTAPS (valid until %s): used from the next connection\n", version, s.bundleExpires);
  // The TLS only keeps a pointer to the PEM, read at the next handshake: it takes the new one now
  // (the old one is gone), and this session goes on as it is.
  if (!useTrust(true)) useTrust(false);
  Guard guard;
  s.attributesDue = true;  // tls_trust_bundle
}

void onTrustPart(uint8_t index, const char *payload, size_t length) {
  State &s = S();
  if (s.trustBuffer == nullptr || index > s.pendingParts || length == 0) return;
  JsonDocument doc;
  if (deserializeJson(doc, payload, length) != DeserializationError::Ok) return;
  if ((doc["version"] | 0L) != s.pendingVersion) return;  // a slice of another bundle
  JsonString data = doc["data"].as<JsonString>();
  size_t offset = (size_t)(index - 1) * P::TRUST_PART_BYTES;
  size_t expected = index < s.pendingParts ? P::TRUST_PART_BYTES : s.pendingSize - offset;
  if (data.isNull() || data.size() != expected) {
    refuseTrustBundle(s.pendingVersion, IOTAPS_FLASH_TEXT("a slice of it has the wrong length"));
    return;
  }
  memcpy(s.trustBuffer + offset, data.c_str(), expected);
  s.trustGot |= (uint8_t)(1u << (index - 1));
  if (s.trustGot == (uint8_t)((1u << s.pendingParts) - 1)) keepTrustBundle();
}

// From onMessage(): true when the topic was the trust bundle's.
bool onTrustMessage(const char *topic, const char *payload, size_t length) {
  if (!TAKES_TRUST_BUNDLES || !S().trustUpdates) return false;
  if (strcmp(topic, P::TRUST_TOPIC) == 0) {
    onTrustManifest(payload, length);
    return true;
  }
  uint8_t index = P::trustPartIndex(topic);
  if (index == 0) return false;
  onTrustPart(index, payload, length);
  return true;
}

// The slices are subscribed only while a newer bundle is being received, and outside the message
// handler (a SUBSCRIBE waits for its SUBACK).
void trustStep() {
  State &s = S();
  if (!TAKES_TRUST_BUNDLES || !s.trustPartsWanted || s.trustPartsSubscribed) return;
  s.trustPartsWanted = false;
  if (s.mqtt->subscribe(P::TRUST_PARTS_FILTER, 1)) {
    s.trustPartsSubscribed = true;
  } else {
    sayWarn("Could not subscribe to the trust bundle's slices (error %d): retrying at the next connection\n",
            s.mqtt->lastError());
    dropTrustPending();
  }
}

// -- The connection -------------------------------------------------------------------------

// The broker closes the connection (or answers SUBACK 0x80) when it refuses a subscription.
// Only a genuine broker refusal turns optional topics (config, rotation, OTA) off until the next
// restart; a transient timeout or error -9 simply retries on the next connection.
bool subscribeAll() {
  State &s = S();
  petWatchdog();
  if (!s.mqtt->subscribe(s.commandTopic.c_str(), 1)) {
    if (s.mqtt->failure() == MqttSession::Refused) {
      sayError("The broker refused the command topic\n");
    } else {
      sayWarn("Could not subscribe to the command topic (error %d); retrying\n", s.mqtt->lastError());
    }
    return false;
  }
  // Every board reads .../config for its intervals and platform defaults.
  petWatchdog();
  if (!s.configRefused && !s.mqtt->subscribe(s.setupTopic.c_str(), 1)) {
    if (s.mqtt->failure() == MqttSession::Refused) {
      sayWarn("The broker refused the config topic\n");
      s.configRefused = true;
    } else {
      sayWarn("Could not subscribe to the config topic (error %d); retrying\n", s.mqtt->lastError());
    }
    return false;
  }
  // Secret rotation: a broker without the topic only leaves rotation off.
  petWatchdog();
  if (s.rotateTopic.length() > 0 && !s.mqtt->subscribe(s.rotateTopic.c_str(), 1)) {
    if (s.mqtt->failure() == MqttSession::Refused) {
      s.rotateTopic = "";
    } else {
      sayWarn("Could not subscribe to the rotation topic (error %d); retrying\n", s.mqtt->lastError());
    }
    return false;
  }
  // Wi-Fi changes (1.0.2): a broker without the topic only leaves them off.
  petWatchdog();
  if (s.wifiTopic.length() > 0 && !s.mqtt->subscribe(s.wifiTopic.c_str(), 1)) {
    if (s.mqtt->failure() == MqttSession::Refused) {
      s.wifiTopic = "";
    } else {
      sayWarn("Could not subscribe to the Wi-Fi change topic (error %d); retrying\n", s.mqtt->lastError());
    }
    return false;
  }
  // No updates here: no need for the topic.
  petWatchdog();
  if (!s.otaRefused && s.updater != nullptr && !s.mqtt->subscribe(s.otaTopic.c_str(), 1)) {
    if (s.mqtt->failure() == MqttSession::Refused) {
      s.otaRefused = true;
      sayWarn("The broker refused the update topic: updates over the air are off until the next restart\n");
    } else {
      sayWarn("Could not subscribe to the update topic (error %d); retrying\n", s.mqtt->lastError());
    }
    return false;
  }
  // Metadata and the viewer, last: a platform without them only leaves
  // them off.
  petWatchdog();
  if (extrasHooks != nullptr) extrasHooks->subscribe();
  // Trust bundles (1.0.2): a broker without the topic only leaves them off until the next start.
  petWatchdog();
  if (TAKES_TRUST_BUNDLES && s.trustUpdates && !s.trustRefused && s.mqtt->connected() &&
      !s.mqtt->subscribe(P::TRUST_TOPIC, 1)) {
    if (s.mqtt->failure() == MqttSession::Refused) {
      s.trustRefused = true;
      sayWarn("The broker refused the trust bundle topic: trust updates are off until the next restart\n");
    } else {
      sayWarn("Could not subscribe to the trust bundle topic (error %d); retrying\n", s.mqtt->lastError());
    }
    return false;
  }
  return s.mqtt->connected();
}

// A wait between half and all of `ms`, at random: boards that lost IoTAPS together (a broker
// restart) come back spread out instead of all at the same moment (1.0.2).
unsigned long jittered(unsigned long ms) {
  unsigned long half = ms / 2;
  return half + (unsigned long)(S().plat->random32() % (ms - half + 1));
}

void backOff() {
  State &s = S();
  s.nextAttemptAt = millis() + jittered(s.backoffMs);
  s.backoffMs = s.backoffMs * 2 > MAX_BACKOFF_MS ? MAX_BACKOFF_MS : s.backoffMs * 2;
}

// Reads the clock from a plain HTTP answer of the broker's host (port 80, the Date header).
bool clockFromHttp() {
  State &s = S();
  Client *plain = s.net->plain();
  if (plain == nullptr) return false;
  plain->setTimeout(CLOCK_HTTP_TIMEOUT_MS);
  if (!plain->connect(s.conn.host.c_str(), 80)) return false;
  String request = "HEAD / HTTP/1.1\r\nHost: " + s.conn.host + "\r\nConnection: close\r\n\r\n";
  plain->write((const uint8_t *)request.c_str(), request.length());
  unsigned long started = millis();
  time_t found = 0;
  String line;
  while (millis() - started < CLOCK_HTTP_TIMEOUT_MS && (plain->connected() || plain->available())) {
    int c = plain->read();
    if (c < 0) {
      s.plat->idle();
      delay(10);
      continue;
    }
    if (c != '\n') {
      if (line.length() < 200) line += (char)c;
      continue;
    }
    line.trim();
    if (line.length() == 0) break;  // the end of the headers
    if (line.length() > 5 && line.substring(0, 5).equalsIgnoreCase("date:")) {
      found = P::parseHttpDate(line.c_str() + 5);
      break;
    }
    line = "";
  }
  plain->stop();
  if (found < P::CLOCK_VALID_AFTER) return false;
  setCurrentTime(found);
  return true;
}

// True when tlsError is a certificate/verification error (mbedTLS X509 verify -0x2700 / -9984,
// or text mentioning cert/verify/X509) rather than a generic socket transport error like 0030 (48).
bool isTlsCertError(int code, const char *text) {
  if (code == -9984 || code == -0x2700) return true;
  if (text != nullptr && (strstr(text, "Cert") != nullptr || strstr(text, "cert") != nullptr ||
                          strstr(text, "X509") != nullptr || strstr(text, "verify") != nullptr)) {
    return true;
  }
  return false;
}

// Why the last connection attempt failed, in words someone at the serial monitor can act on.
void explainConnectFailure() {
  State &s = S();
  MqttSession::Failure failure = s.mqtt->failure();
  int code = s.mqtt->returnCode();
  // A handshake that never got a CONNACK used to be reported as return code 6. That value
  // is not a broker refusal (those are 1 to 5), so it must not hide the TLS error.
  if (failure == MqttSession::Refused && code >= 1 && code <= 5) {
    if (code == 4 || code == 5) s.refused = true;  // the status LED shows the error
    if (code == 4) {
      sayError("IoTAPS refused the credential (bad username or password): issue a new one on the device's Connect tab\n");
    } else if (code == 5) {
      sayError("IoTAPS refused the connection (not authorised): the client ID must be the device ID and the device enabled\n");
    } else if (code == 2) {
      sayError("IoTAPS refused the connection (identifier rejected, return code 2): the client ID must be the device ID, "
               "and the keepalive at most %u s\n",
               (unsigned)BROKER_MAX_KEEPALIVE_S);
    } else {
      sayWarn("IoTAPS refused the connection (return code %d)\n", code);
    }
    return;
  }
  if (failure == MqttSession::NetworkFailed) {
    char tls[96] = {0};
    int tlsError = s.net->tlsError(tls, sizeof(tls));
    if (tlsError != 0) {
      if (tlsError == -1) {
        sayWarn("TLS to %s:%u did not finish before the handshake time limit. The board retries.\n",
                s.conn.host.c_str(), s.conn.port);
        return;
      }
      if (tlsError == -32512) {
        sayError("TLS to %s:%u failed: not enough memory for the handshake (%d). The board retries.\n",
                 s.conn.host.c_str(), s.conn.port, tlsError);
        return;
      }
      if (isTlsCertError(tlsError, tls)) {
        sayError("TLS to %s:%u failed: %s (%d). The board retries. Check the board's date and the root certificate\n",
                 s.conn.host.c_str(), s.conn.port, tls, tlsError);
      } else {
        sayWarn("TLS to %s:%u failed: %s (%d). The board retries.\n",
                s.conn.host.c_str(), s.conn.port, tls, tlsError);
      }
      return;
    }
    sayWarn("Could not reach %s:%u. Some networks (college, office, guest Wi-Fi) block port %u: try another network or "
            "a phone hotspot\n",
            s.conn.host.c_str(), s.conn.port, s.conn.port);
  }
}

// A new firmware on trial that has not reached IoTAPS goes back to the previous one (MCUboot; the
// ESP32 from 1.0.2): after Updater::TRIAL_MS with the network up (or without trust in the
// broker, the firmware's own fault), or TRIAL_MAX_MS in all, when iotapsRestartAllowed() agrees.
// Checked every network step, also while Wi-Fi setup is open. Any restart before the firmware
// reached IoTAPS, planned or not, goes back too: the bootloader decides that.
void trialStep() {
  State &s = S();
  if (!s.onTrial) return;
  unsigned long now = millis();
  if (s.networkReported || !s.trusted) s.trialNetMs += now - s.trialTickAt;
  s.trialTickAt = now;
  bool withNetwork = s.trialNetMs >= Updater::TRIAL_MS;
  if (!withNetwork && now - s.begunAt < Updater::TRIAL_MAX_MS) return;
  if (!iotapsRestartAllowed()) return;  // asked again at the next step
  String why = newFirmware(s.trialVersion);
  why += IOTAPS_FLASH_TEXT(" did not reach IoTAPS in ");
  why += String((withNetwork ? Updater::TRIAL_MS : Updater::TRIAL_MAX_MS) / 60000);
  why += withNetwork ? IOTAPS_FLASH_TEXT(" min with the network up") : IOTAPS_FLASH_TEXT(" min");
  sayWarn("\n%s: restarting into the previous firmware\n", why.c_str());
  if (s.storeReady) s.store->saveOtaOutcome(s.otaId, rolledBackOutcome(why));
  beforeRestart(PLANNED_TRIAL);
  if (!s.updater->rollBack()) s.plat->restart();  // a restart before confirm() goes back as well
}

// The new firmware reached IoTAPS: kept (until now its bootloader would go back). It is on
// probation until it has run CRASH_WINDOW_S once: a crash loop before that goes back too (1.0.2).
void keepTrial() {
  State &s = S();
  s.onTrial = false;
  s.updater->confirm();
  say("Update confirmed: this firmware is kept\n");
  if (s.storeReady && s.otaId.length() > 0) {
    String id, status;
    s.store->takeOtaOutcome(id, status);  // "rolled back", for a restart before now
    if (!s.startSettled) {
      JsonDocument stats;
      readStats(stats);
      stats["probation"]["id"] = s.otaId;
      stats["probation"]["version"] = s.trialVersion;
      String image = s.updater->imageId();
      if (image.length() > 0) stats["probation"]["image"] = image;
      s.probation = writeStats(stats);
    }
  }
  if (s.otaStatus.length() > 0) reportOta();  // "updated to ...", held back until the firmware is kept
}

// This run passed CRASH_WINDOW_S (1.0.2): not a crash loop, and an update on probation is kept for good.
void settleStart() {
  State &s = S();
  if (s.startSettled || millis() - s.begunAt < CRASH_WINDOW_S * 1000UL) return;
  s.startSettled = true;
  if (s.crashLoop == 0 && !s.probation) return;
  s.crashLoop = 0;
  s.probation = false;
  JsonDocument stats;
  readStats(stats);
  stats.remove("crash_loop");
  stats.remove("probation");
  writeStats(stats);
}

// At begin(): the outcome the last update left, and whether this start tries a new firmware
// (1.0.2). On trial, the store keeps "failed: rolled back" until the firmware reached IoTAPS: if
// it restarts before that, its bootloader goes back, and the previous firmware reports why.
void takeUpdateOutcome() {
  State &s = S();
  String id, status;
  bool waiting = s.storeReady && s.store->takeOtaOutcome(id, status);
  s.onTrial = s.updater != nullptr && s.updater->trialBoot();
  if (s.onTrial && s.storeReady && !waiting) {
    // Not an image IoTAPS installed (ArduinoOTA, the sketch's own updater): kept at once, as the
    // board's core keeps it without the library.
    s.updater->confirm();
    s.onTrial = false;
  }
  if (!waiting) return;
  String version = status.startsWith(UPDATED_TO) ? status.substring(strlen(UPDATED_TO)) : String();
  s.otaId = id;
  s.otaStatus = status;
  if (s.onTrial) {
    s.trialVersion = version;
    String why = newFirmware(version);
    why += IOTAPS_FLASH_TEXT(" restarted before it reached IoTAPS");
    s.store->saveOtaOutcome(id, rolledBackOutcome(why));
    return;  // reported once the firmware is kept (keepTrial)
  }
  // The new firmware never started the library (a crash before IoTAPS.begin()): the bootloader
  // gave it up and this is the previous firmware again.
  if (version.length() > 0 && s.updater != nullptr && s.updater->rolledBack()) {
    String why = version;
    why += IOTAPS_FLASH_TEXT(" restarted before it started IoTAPS");
    s.otaStatus = rolledBackOutcome(why);
  }
  reportOta();
}

// Opt-in only (offlineRestartMs, default 0): network and server problems never restart the board.
void restartIfOfflineTooLong() {
  State &s = S();
  if (s.cfg.offlineRestartMs == 0 || s.linked || millis() - s.offlineSince < s.cfg.offlineRestartMs) return;
  sayWarn("\nNo connection to IoTAPS for %lu s: restarting (offlineRestartMs)\n", s.cfg.offlineRestartMs / 1000);
  restartNow(PLANNED_OFFLINE);
}

void dot() {
  State &s = S();
  if (millis() - s.lastDot >= 500) {
    say(".");
    s.lastDot = millis();
  }
}

// TLS that cannot get memory for its handshake does not heal by retrying with the same heap:
// after TLS_MEMORY_FAILURES in a row since the last connection the board restarts cleanly, unless
// the sketch turned that off or iotapsRestartAllowed() says not now (1.0.2).
void healTlsMemory() {
  State &s = S();
  if (s.mqtt->failure() != MqttSession::NetworkFailed) return;
  char text[96] = {0};
  int code = s.net->tlsError(text, sizeof(text));
  if (code != TLS_NO_MEMORY_MBEDTLS && code != TLS_NO_MEMORY_BEARSSL) return;
  if (s.tlsMemoryFailures < 255) s.tlsMemoryFailures++;
  if (!s.cfg.tlsMemoryRestart || s.tlsMemoryFailures < TLS_MEMORY_FAILURES || !iotapsRestartAllowed()) return;
  sayWarn("TLS could not get memory for its handshake %u times in a row: restarting to free it (tlsMemoryRestart)\n",
          (unsigned)s.tlsMemoryFailures);
  restartNow(PLANNED_TLS_MEMORY);
}

// CONNACK 2 (identifier rejected) is what an MQTT 3.1.1 broker answers to a keepalive above its
// limit (IoTAPS: 300 s). A keepalive the sketch or IoTAPS chose then gives way to the library's,
// for this boot, and the board tries again at once (1.0.2). True when it did.
bool keepAliveRefused() {
  State &s = S();
  if (s.mqtt->failure() != MqttSession::Refused || s.mqtt->returnCode() != 2) return false;
  if (s.cfg.keepAliveSeconds == LIBRARY_KEEPALIVE_S) return false;
  sayWarn("IoTAPS refused the keepalive of %u s (identifier rejected; its broker takes at most %u s): using %u s\n",
          (unsigned)s.cfg.keepAliveSeconds, (unsigned)BROKER_MAX_KEEPALIVE_S, (unsigned)LIBRARY_KEEPALIVE_S);
  s.cfg.keepAliveSeconds = LIBRARY_KEEPALIVE_S;
  s.pendingKeepAlive = 0;
  if (s.cfg.linkTimeoutMs < 0) s.linkTimeoutMs = (unsigned long)LIBRARY_KEEPALIVE_S * 1500UL + 3UL * s.cfg.replyTimeoutMs;
  s.mqtt->setOptions(LIBRARY_KEEPALIVE_S, s.cfg.replyTimeoutMs);
  s.nextAttemptAt = millis();
  return true;
}

// One step towards IoTAPS: the network, the clock, then the broker. Each wait is bounded by
// the network's timeouts (tcpTimeoutMs, tlsHandshakeSeconds, replyTimeoutMs).
void connectStep() {
  State &s = S();
  restartIfOfflineTooLong();
  if (!s.trusted) return;
  if (!s.networkStarted) {
    say("Connecting to the network (%s)", s.net->kind());
    s.networkStarted = true;
  }
  unsigned long now = millis();
  // A Wi-Fi change on trial is joined alone (1.0.2); the chooser waits for its outcome.
  bool trying = s.changeOn && s.changeLeft && !s.changeReverting;
  if (!(trying ? s.net->step(now) : wifiStep(now))) {
    markStep(STEP_WIFI);
    s.networkReported = false;
    // Wi-Fi down for setupAfterMs (a moved router, a changed password), before or after the
    // board was online: setup again (setupDue).
    if (s.wifiDownSince == 0) s.wifiDownSince = stamp(now);
    if (setupDue(now)) {
      sayWarn("\nNo Wi-Fi for %lu s\n", (now - s.wifiDownSince) / 1000);
      startSetup();
      return;
    }
    dot();
    return;
  }
  if (s.wifiDownSince != 0) {
    s.wifiDownSince = 0;
    s.setupSkips = 0;
    s.skipLimitSaid = false;
  }
  if (!s.networkReported) {
    String about = s.net->describe();
    if (s.wifiChoosing) about = "\"" + s.conn.wifiSsid + "\"" + (about.length() > 0 ? ", " + about : String());
    say("\nNetwork up%s%s\n", about.length() > 0 ? ", " : "", about.c_str());
    s.networkReported = true;
    s.wifiUpAt = now;
  }
  // Several Wi-Fi networks (1.0.2): IoTAPS out of reach over this one (no internet behind it, a
  // sign-in page) for WIFI_NO_IOTAPS_MS: the others first. A deliberate hold never comes here.
  if (s.wifiChoosing && now - s.wifiUpAt >= WIFI_NO_IOTAPS_MS && now - s.offlineSince >= WIFI_NO_IOTAPS_MS) {
    sayWarn("\nIoTAPS out of reach over Wi-Fi \"%s\" for %lu s: trying the other networks first\n", s.conn.wifiSsid.c_str(),
            WIFI_NO_IOTAPS_MS / 1000);
    s.wifiChooser.giveUp();
    return;
  }
  // A TLS certificate is only valid at the right date and time.
  if (currentTime() < P::CLOCK_VALID_AFTER) {
    markStep(STEP_CLOCK);
    if (!s.clockStarted) {
      s.net->startClock();
      say("Setting the clock");
      s.clockStarted = true;
      s.clockStartedAt = millis();
    }
    time_t handed = s.net->syncedTime();
    if (handed >= P::CLOCK_VALID_AFTER) setCurrentTime(handed);
    bool fallbackDue = s.cfg.httpClockFallback && (!s.clockHttpTried || millis() - s.clockHttpAt >= CLOCK_HTTP_RETRY_MS) &&
                       millis() - s.clockStartedAt >= CLOCK_HTTP_AFTER_MS;
    if (currentTime() < P::CLOCK_VALID_AFTER && fallbackDue) {
      if (!s.clockHttpTried) {
        sayWarn("\nNo answer from the time servers (this network may block NTP, UDP port 123); reading the time from %s\n",
                s.conn.host.c_str());
      }
      s.clockHttpTried = true;
      s.clockHttpAt = millis();
      if (clockFromHttp()) {
        say("Clock set from %s", s.conn.host.c_str());
      } else {
        sayWarn("Could not read the time from %s:80; trying again", s.conn.host.c_str());
      }
    }
    if (currentTime() < P::CLOCK_VALID_AFTER) {
      if (!s.cfg.httpClockFallback && !s.clockStuckReported && millis() - s.clockStartedAt >= CLOCK_HTTP_AFTER_MS) {
        sayWarn("\nStill no time from the network; httpClockFallback is off");
        s.clockStuckReported = true;
      }
      dot();
      return;
    }
  }
  if (!s.clockReported) {
    say(" done\n");
    s.clockReported = true;
  }
  if ((long)(millis() - s.nextAttemptAt) < 0) return;
  chooseTrust();
  sayDebug("Connecting to %s:%u with TLS...\n", s.conn.host.c_str(), s.conn.port);
  applyPendingKeepAlive();
  // Every attempt is a new session, and the will goes with CONNECT, so it is set right before.
  nextSession();
  char will[P::STATUS_BUFFER];
  P::statusPayload(will, sizeof(will), false, s.session, s.heartbeatSeconds);
  s.mqtt->setWill(s.statusTopic.c_str(), will, false, 1);
  if (defines.dump != nullptr) {
    String who = "client " + s.conn.clientId + ", user " + s.conn.username;  // never the password
    defines.dump(">", "CONNECT", who.c_str(), who.length());
  }
  markStep(STEP_CONNECT);  // DNS, TLS and the MQTT CONNECT
  unsigned long connectStarted = millis();
  if (s.mqtt->connect(s.conn.clientId.c_str(), s.conn.username.c_str(), connectPassword())) {
    s.refused = false;
    s.tlsMemoryFailures = 0;
    s.trustCertFailures = 0;
    // What the handshake cost (1.0.2): the trust a board can afford is measured with this.
    sayDebug("TLS and MQTT connect: %lu ms, free memory %ld B, largest block %ld B\n", millis() - connectStarted,
             s.plat->freeHeap(), s.plat->largestBlock());
    connectedWith();
    markStep(STEP_SUBSCRIBE);
    // Subscribe on the clean post-CONNACK stream before publishing QoS 1 status, so a delayed
    // PUBACK can never collide with SUBACK and trigger error -9 (missing or wrong packet).
    if (subscribeAll()) {
      publishStatus(true, 1);
      s.lastStatusAt = millis();
      markStep(STEP_ONLINE);
      say("Connected to IoTAPS\n");
      if (s.onTrial) keepTrial();
      wifiChangeLinked();
      noteWifiWorked();
      s.links++;
      s.offlineTotalMs += millis() - s.offlineSince;
      s.linked = true;
      s.online = true;
      s.linkedAt = millis();
      s.lastNudgeAt = millis();
      {
        Guard guard;
        s.attributesDue = true;
        s.syncWanted = false;  // the new subscription brings the retained commands already
      }
      queueEvent(IoTAPSEventRegistrar::Connected);
      return;
    }
    s.mqtt->close();
  }
  if (keepAliveRefused()) return;  // not the secret's fault: the same secret again, at once
  if (s.rotUsingPending) {
    // IoTAPS has not switched to the next secret yet: the current one, at once.
    s.rotPendingFailed = true;
    s.nextAttemptAt = millis();
    return;
  }
  int refusedWith = s.mqtt->failure() == MqttSession::Refused ? s.mqtt->returnCode() : 0;
  if (s.rotPending.length() > 0 && (refusedWith == 4 || refusedWith == 5)) {
    // The current secret is refused: IoTAPS switched to the next one while the try with it failed
    // for another reason (a network blip). The next try uses the next secret again (1.0.2).
    s.rotPendingFailed = false;
  }
  sayWarn("MQTT connection failed (error %d, return code %d); retrying in %lu s\n", s.mqtt->lastError(),
          s.mqtt->returnCode(), s.backoffMs / 1000);
  explainConnectFailure();
  countTrustFailure();
  healTlsMemory();
  backOff();
}

// True when this turn will send a QoS 1 publish. Its PUBACK is the liveness check, so a
// keepalive ping must not go out first: lwmqtt then reads the PINGRESP where it requires a
// PUBACK and reports error -9 (missing or wrong packet), which drops the connection.
bool qos1Due() {
  State &s = S();
  bool boardDue = s.lastBoardAt == 0 || millis() - s.lastBoardAt >= healthEveryMs();
  Guard guard;
  JsonObject all = s.metrics.as<JsonObject>();
  bool queued = !all.isNull() && all.size() > 0;
  return boardDue || queued || s.attributesDue || s.syncWanted || (extrasHooks != nullptr && extrasHooks->due());
}

// syncAll(): subscribing to the command topic again makes the broker send every retained command
// on it once more (MQTT 3.1.1, 3.8.4), which are the values of the keys that sync on reconnect.
// After the turn's loop() and never in a ping's turn, so the SUBACK is the next reply.
void syncIfWanted() {
  State &s = S();
  {
    Guard guard;
    if (!s.syncWanted) return;
    s.syncWanted = false;
  }
  if (!s.mqtt->subscribe(s.commandTopic.c_str(), 1)) {
    if (s.mqtt->failure() == MqttSession::Refused) {
      sayError("syncAll: the broker refused the command topic\n");
    } else {
      sayWarn("syncAll: could not subscribe to the command topic (error %d)\n", s.mqtt->lastError());
    }
  }
}

// The link watchdog: nothing received for linkTimeoutMs closes the connection; a quiet link
// gets a ping after a keepalive period, so a live broker always has something to answer.
// Returns true when a ping was written. The caller must not publish in that same turn.
bool watchLink() {
  State &s = S();
  if (!s.linked || !s.mqtt->connected()) return false;
  unsigned long now = millis();
  unsigned long inboundSilence = now - s.mqtt->lastInboundAt();
  if (s.linkTimeoutMs > 0 && inboundSilence >= s.linkTimeoutMs) {
    sayWarn("Link silent for %lu s: reconnecting\n", inboundSilence / 1000);
    s.mqtt->close();
    return false;
  }
  unsigned long keepAliveMs = (unsigned long)s.cfg.keepAliveSeconds * 1000UL;
  if (qos1Due()) return false;
  if (keepAliveMs > 0 && inboundSilence >= keepAliveMs && now - s.lastNudgeAt >= keepAliveMs) {
    s.mqtt->ping();
    s.lastNudgeAt = now;
    return true;
  }
  return false;
}

void lostConnection() {
  State &s = S();
  s.rotPendingFailed = false;  // the next connection tries the next secret again
  s.linked = false;
  s.online = false;
  s.offlineSince = millis();
  sayWarn("Connection to IoTAPS lost (error %d)\n", s.mqtt->lastError());
  // A connection that keeps dropping soon after it was made backs off like a failed one. After a
  // stable link the first try comes within RECONNECT_SPREAD_MS, at a moment of this board's own.
  if (millis() - s.linkedAt < STABLE_LINK_MS) {
    backOff();
  } else {
    s.backoffMs = 1000;
    s.nextAttemptAt = millis() + s.plat->random32() % (RECONNECT_SPREAD_MS + 1);
  }
  queueEvent(IoTAPSEventRegistrar::Disconnected);
}

// What the sketch (or a hook) asked of the network: a new link, a hold, a restart.
void processRequests() {
  State &s = S();
  bool reset, hold, restart, forget;
  {
    Guard guard;
    reset = s.resetWanted;
    hold = s.heldWanted;
    restart = s.restartWanted;
    forget = s.forgetWanted;
    s.resetWanted = false;
    s.forgetWanted = false;
  }
  if (forget) {
    forgetWifi();
    restart = true;  // the setup button and forget-wifi restart into setup
  }
  if (restart) {
    if (s.started && s.mqtt != nullptr) {
      publishAll(true);
      disconnectCleanly(forget ? P::REASON_SETUP : P::REASON_RESTART);
    }
    restartNow(forget ? PLANNED_SETUP : PLANNED_RESTART);
    return;
  }
  if (hold != s.held) {
    s.held = hold;
    if (hold && s.started && s.mqtt != nullptr) {
      publishAll(true);
      disconnectCleanly(nullptr);  // the gateway holds a silent board: an ordinary offline
      if (s.linked) lostConnection();
    }
    if (!hold) {
      s.backoffMs = 1000;
      s.nextAttemptAt = millis();
    }
  }
  if (reset && s.started && s.mqtt != nullptr) {
    s.mqtt->close();
    if (s.linked) lostConnection();
    s.net->reset();
    s.networkStarted = false;
    s.backoffMs = 1000;
    s.nextAttemptAt = millis();
  }
}

// The network says its link went down (a Wi-Fi drop) while the session still looks alive: after
// LINK_DOWN_GRACE_MS (a roam is back sooner) the session is closed, so the board reconnects as
// soon as the link is back instead of after the link watchdog (1.0.2).
void watchNetworkLink() {
  State &s = S();
  unsigned long now = millis();
  if (!s.linked || !s.mqtt->connected()) {
    s.linkDownSince = 0;
    return;
  }
  if (now - s.linkCheckedAt < LINK_CHECK_MS) return;
  s.linkCheckedAt = now;
  if (s.net->linkUp()) {
    s.linkDownSince = 0;
    return;
  }
  if (s.linkDownSince == 0) {
    s.linkDownSince = stamp(now);
    return;
  }
  if (now - s.linkDownSince < LINK_DOWN_GRACE_MS) return;
  s.linkDownSince = 0;
  String why = s.net->downReason();
  sayWarn("\nThe %s link went down%s%s%s: reconnecting\n", s.net->kind(), why.length() > 0 ? " (" : "", why.c_str(),
          why.length() > 0 ? ")" : "");
  s.mqtt->close();
}

// Several networks (MultiNetwork): tells the network whether IoTAPS is reached, lets it try an
// earlier network while connected, and starts over when it moved to another one.
void followNetworkSwitch() {
  State &s = S();
  unsigned long now = millis();
  s.net->linkState(s.linked || s.held, now);
  if (s.linked && s.mqtt->connected()) s.net->poll(now);
  unsigned long switches = s.net->switches();
  if (switches == s.netSwitches) return;
  s.netSwitches = switches;
  say("\nNetwork: switching to %s (%s)\n", s.net->kind(), s.net->switchReason());
  if (s.mqtt->connected()) s.mqtt->close();
  if (s.linked) lostConnection();
  s.networkStarted = false;
  s.networkReported = false;
  s.backoffMs = 1000;
  s.nextAttemptAt = now;
  Guard guard;
  s.attributesDue = true;  // net_type and the network's details changed
}

// A slow leak or fragmentation (1.0.2): free memory or the largest free block below the chip's
// floor for LOW_MEMORY_MS in a row restarts the board before it hangs, at a quiet moment (no update
// or setup under way, iotapsRestartAllowed()), "offline" first. Only after the memory was above
// the floor earlier in this run: memory low from the start is said, as a restart would not heal it.
void watchMemory() {
  State &s = S();
  unsigned long now = millis();
  if (now - s.memoryCheckedAt < MEMORY_CHECK_MS) return;
  s.memoryCheckedAt = now;
  long heapFloor = s.plat->heapFloor(), blockFloor = s.plat->blockFloor();
  long heap = heapFloor > 0 ? s.plat->freeHeap() : -1;
  long block = blockFloor > 0 ? s.plat->largestBlock() : -1;
  if (heap < 0 && block < 0) return;  // no floor, or the board cannot tell
  bool low = (heap >= 0 && heap < heapFloor) || (block >= 0 && block < blockFloor);
  if (!low) {
    s.memoryWasFine = true;
    s.lowMemorySince = 0;
    return;
  }
  if (s.lowMemorySince == 0) s.lowMemorySince = stamp(now);
  if (!s.lowMemorySaid) {
    s.lowMemorySaid = true;
    if (!s.memoryWasFine) {
      sayWarn("Low memory since the start: %ld B free, largest block %ld B. A restart would not help: check the "
              "sketch's buffers\n", heap, block);
    } else if (s.cfg.lowMemoryRestart) {
      sayWarn("Low memory: %ld B free, largest block %ld B; restarting in %lu min if it stays so (lowMemoryRestart)\n",
              heap, block, LOW_MEMORY_MS / 60000);
    } else {
      sayWarn("Low memory: %ld B free, largest block %ld B\n", heap, block);
    }
  }
  if (!s.cfg.lowMemoryRestart || !s.memoryWasFine || now - s.lowMemorySince < LOW_MEMORY_MS) return;
  if (s.inOta || s.otaPending || s.inSetup || s.consoleHold || !iotapsRestartAllowed()) return;
  sayWarn("Memory stayed below the floor for %lu min: restarting (lowMemoryRestart)\n", LOW_MEMORY_MS / 60000);
  if (s.mqtt->connected()) {
    publishAll(true);  // what is waiting goes first
    disconnectCleanly(P::REASON_RESTART);
  }
  restartNow(PLANNED_LOW_MEMORY);
}

// The network's step. It may wait for the network (each wait bounded); with a task of its own
// it never holds up loop().
void networkTurn() {
  State &s = S();
  s.netBeatAt = millis();
  petWatchdog();
  processRequests();
  trialStep();
  settleStart();
  if (consoleStep() || s.mqtt == nullptr) {
    s.plat->idle();
    return;
  }
  tickRecord();
  watchMemory();
  if (s.inSetup) {
    markStep(STEP_SETUP);
    setupStep();
    s.plat->idle();
    return;
  }
  lingerStep();
  followNetworkSwitch();
  wifiChangeStep();
  if (s.otaPending && s.mqtt->connected() && iotapsOtaAllowed()) {
    s.inOta = true;  // a download is the one long wait by design: not a stuck network
    s.netState = IOTAPS_STATE_UPDATING;
    runOta();
    s.inOta = false;
    s.netBeatAt = millis();
  }
  watchNetworkLink();
  // A ping's reply must be read by loop() before any publish. Publishing in the same
  // turn is what turns a live session into error -9 and a TLS reconnect that fails with
  // mbedtls -1 (UNKNOWN ERROR CODE 0001).
  bool probed = false;
  if (s.mqtt->connected()) {
    s.mqtt->loop();
    probed = watchLink();
  }
  if (!s.mqtt->connected()) {
    if (s.linked) lostConnection();
    if (!s.held) connectStep();
  }
  if (probed) {
    s.plat->idle();
    return;
  }
  // The status heartbeat: QoS 0, so it never waits for an acknowledgement (IoTAPS allows
  // three to go missing before it shows the device offline).
  if (s.linked && s.mqtt->connected() && millis() - s.lastStatusAt >= (unsigned long)s.heartbeatSeconds * 1000UL) {
    publishStatus(true, 0);
    s.lastStatusAt = millis();
  }
  if (s.linked && s.mqtt->connected()) {
    trustStep();
    syncIfWanted();
    if (s.mqtt->connected()) publishAll(false);
    if (s.mqtt->connected() && s.groupStep != nullptr) s.groupStep(true);
    if (s.mqtt->connected()) drainStored();
    if (s.mqtt->connected()) flushLogs();
  } else if (s.hasConnection) {
    storeOffline();
    if (s.groupStep != nullptr) s.groupStep(false);
  }
  // Events, properties, metadata, the viewer and the time zone.
  if (extrasHooks != nullptr && s.hasConnection) extrasHooks->network(s.linked && s.mqtt->connected());
  s.plat->idle();
}

// The turn, then what the board does now (the status LED and onStateChange read it).
void networkStep() {
  State &s = S();
  s.inNetworkStep = true;
  networkTurn();
  s.netState = computeState();
  s.inNetworkStep = false;
}

// Where the network runs inside run(): a loop() that waits longer than the keepalive between two
// run() calls lets the broker drop the board. Said once (1.0.2).
void noteRunGap() {
  State &s = S();
  unsigned long now = millis();
  unsigned long gap = s.lastRunAt == 0 ? 0 : now - s.lastRunAt;
  s.lastRunAt = now;
  if (s.runGapSaid || !s.linked || gap < (unsigned long)s.cfg.keepAliveSeconds * 1000UL) return;
  s.runGapSaid = true;
  sayWarn("\nloop() did not call IoTAPS.run() for %lu s, longer than the MQTT keepalive (%u s): the broker may drop "
          "the board. Wait with IoTAPS.delay() instead of delay()\n",
          gap / 1000, (unsigned)s.cfg.keepAliveSeconds);
}

void networkTask(void *) {
  State &s = S();
  if (s.cfg.watchdogSeconds > 0) {
    s.watching = s.plat->watchTask(s.cfg.watchdogSeconds);
    if (s.watching) say("The network task is under a %u s watchdog\n", (unsigned)s.cfg.watchdogSeconds);
  }
  for (;;) {
    networkStep();
    delay(TASK_PAUSE_MS);
  }
}

// Asks the network for something; without a task of its own it happens at once.
template <typename Change>
void request(Change change) {
  State &s = S();
  {
    Guard guard;
    change(s);
  }
  if (!s.background) processRequests();
}

void requestForget() {
  request([](State &s) { s.forgetWanted = true; });
}

}  // namespace

// -- Public functions used by adapters and tests --------------------------------------------

namespace iotaps {
bool builtInCommand(const String &line) { return runBuiltIn(line); }
// From an update's download, where the network runs inside run(): the LED keeps its rhythm.
void busyTick() {
  if (theState == nullptr) return;
  petWatchdog();  // the download feeds the watchdog chunk by chunk (1.0.2)
  if (!theState->background) ledStep();
}
time_t now() { return currentTime(); }
// Drops the core's state (host tests start every scenario from scratch).
void resetForTests() {
  delete theState;
  theState = nullptr;
  // What a test's calls asked for goes; what the binary's macros registered stays.
  extrasUsedMeta = extrasUsedViewer = false;
  extrasHooks = extrasRegisteredMeta || extrasRegisteredViewer ? &EXTRAS_HOOKS : nullptr;
}
void holdConnection(bool hold) {
  request([hold](State &s) { s.heldWanted = hold; });
}
bool identifyBoard(unsigned long ms) { return identify(ms); }  // from a setup portal's poll(), on the network's side
}  // namespace iotaps

void iotapsResetLink() {
  if (theState == nullptr || !theState->started) return;
  request([](State &s) { s.resetWanted = true; });
}

// -- IoTAPSClass ----------------------------------------------------------------------------

void IoTAPSClass::begin(const char *ssid, const char *password, const IoTAPSConfig &config) {
  Network *network = S().multi != nullptr ? S().multi : defaultNetwork();
  if (network == nullptr) {
    textOut().println("IoTAPS: this board has no Wi-Fi of its own: use IoTAPS.begin(network) (or begin(network, "
                      "config)) with IoTAPSEthernet.h or IoTAPSCellular.h, or IoTAPS.addNetwork(network)");
    return;
  }
  S().compiledSsid = ssid != nullptr ? ssid : "";
  S().compiledPassword = password != nullptr ? password : "";
  begin(*network, config);
}

namespace {
// The two-value begin() keeps its own copies, so the sketch may pass temporary strings.
String loginId, loginSecret;
IoTAPSConfig loginConfig(const char *deviceId, const char *secret) {
  loginId = deviceId != nullptr ? deviceId : "";
  loginSecret = secret != nullptr ? secret : "";
  IoTAPSConfig config;
  config.deviceId = loginId.c_str();
  config.secret = loginSecret.c_str();
  return config;
}
}  // namespace
void IoTAPSClass::begin(const char *ssid, const char *password, const char *deviceId, const char *secret) {
  begin(ssid, password, loginConfig(deviceId, secret));
}
void IoTAPSClass::begin(Network &network, const char *deviceId, const char *secret) {
  begin(network, loginConfig(deviceId, secret));
}
// Two texts: the Wi-Fi with the #define style (unless they are the defined device ID), else the
// device ID and the secret as before.
void IoTAPSClass::begin(const char *first, const char *second) {
  if (defines.deviceId != nullptr && (first == nullptr || strcmp(first, defines.deviceId) != 0)) {
    beginDefined(first, second, nullptr);
    return;
  }
  begin(nullptr, nullptr, loginConfig(first, second));
}

void IoTAPSClass::beginDefined(const char *ssid, const char *password, Network *network) {
  if (defines.deviceId == nullptr) {
    textOut().println("IoTAPS.begin(): #define IOTAPS_DEVICE_ID and IOTAPS_DEVICE_SECRET above #include <IoTAPS.h> "
                      "(the device's Connect tab)");
    return;
  }
  IoTAPSConfig config = loginConfig(defines.deviceId, defines.secret);
  if (network != nullptr) {
    begin(*network, config);
  } else {
    begin(ssid, password, config);
  }
}

String IoTAPSClass::templateId() const { return defines.templateId != nullptr ? String(defines.templateId) : String(); }

namespace {
// IoTAPS.wifi() on a board without Wi-Fi: a network that never comes up.
class NoClient : public Client {
 public:
  int connect(IPAddress, uint16_t) override { return 0; }
  int connect(const char *, uint16_t) override { return 0; }
  size_t write(uint8_t) override { return 0; }
  size_t write(const uint8_t *, size_t) override { return 0; }
  int available() override { return 0; }
  int read() override { return -1; }
  int read(uint8_t *, size_t) override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
  void stop() override {}
  uint8_t connected() override { return 0; }
  operator bool() override { return false; }
};
class NoNetwork : public Network {
 public:
  const char *kind() const override { return "none"; }
  void begin() override {}
  bool step(unsigned long) override { return false; }
  void reset() override {}
  bool trust(const char *) override { return false; }
  Client &secure() override { return client_; }
 private:
  NoClient client_;
};
}  // namespace

IoTAPSClass &IoTAPSClass::addNetwork(Network &network) {
  if (theState != nullptr && theState->started) {
    textOut().println("IoTAPS.addNetwork() goes before IoTAPS.begin()");
    return *this;
  }
  State &s = S();
  // Made here, so a sketch with one network carries none of it.
  if (s.multi == nullptr) s.multi = new MultiNetwork();
  if (!s.multi->add(network)) {
    textOut().println("IoTAPS.addNetwork(): at most 4 networks, each once");
  }
  return *this;
}
IoTAPSClass &IoTAPSClass::addWifi(const char *ssid, const char *password) {
  if (theState != nullptr && theState->started) {
    textOut().println("IoTAPS.addWifi() goes before IoTAPS.begin()");
    return *this;
  }
  State &s = S();
  const char *key = password != nullptr ? password : "";
  if (!wifiUsable(ssid, key)) {
    textOut().println("IoTAPS.addWifi(): a network name of 1 to 32 bytes, and a password of at most 64");
    return *this;
  }
  for (uint8_t i = 0; i < s.addedWifiCount; i++) {
    if (s.addedWifi[i].ssid == ssid) {
      s.addedWifi[i].password = key;  // the same network again: its last password
      return *this;
    }
  }
  if (s.addedWifiCount >= WIFI_SKETCH_MAX - 1) {
    textOut().println("IoTAPS.addWifi(): at most 4 networks beside begin()'s");
    return *this;
  }
  s.addedWifi[s.addedWifiCount].ssid = ssid;
  s.addedWifi[s.addedWifiCount].password = key;
  s.addedWifiCount++;
  return *this;
}
Network &IoTAPSClass::wifi() {
  Network *network = defaultNetwork();
  if (network != nullptr) return *network;
  static NoNetwork none;  // made on the first call: a sketch that never asks carries none of it
  return none;
}
// Returns at once on every board: the console, the network and the broker all come from
// IoTAPS.run() or the network task afterwards.
void IoTAPSClass::begin(Network &network, const IoTAPSConfig &config) {
  if (theState != nullptr && theState->started) {
    textOut().println("IoTAPS.begin() runs once; restart the board for another connection");
    return;
  }
  State &s = S();
  // setConfigTimeout() and setConfigSkipLimit() may come before begin().
  unsigned long configTimeout = s.cfg.configTimeoutMs;
  uint8_t configSkips = s.cfg.configSkipLimit;
  s.cfg = config;
  // IOTAPS_FIRMWARE names the firmware unless the sketch's IoTAPSConfig already does.
  if (defines.firmware != nullptr && strcmp(s.cfg.firmware, IoTAPSConfig().firmware) == 0) s.cfg.firmware = defines.firmware;
  if (s.configTimeoutChosen) s.cfg.configTimeoutMs = configTimeout;
  if (s.configSkipChosen) s.cfg.configSkipLimit = configSkips;
  s.sketchOwns = sketchOwns(config);
  s.heartbeatSeconds = P::clampHeartbeat(config.heartbeatSeconds);
  if (config.linkTimeoutMs < 0) {
    s.linkTimeoutMs = (unsigned long)config.keepAliveSeconds * 1500UL + 3UL * config.replyTimeoutMs;
  } else {
    s.linkTimeoutMs = (unsigned long)config.linkTimeoutMs;
  }
  s.queueSize = config.maxQueuedCommands > 0 ? config.maxQueuedCommands : 1;
  s.queued = new P::Command[s.queueSize];
  s.dispatching = new P::Command[s.queueSize];
  s.rememberSize = config.maxRemembered;
  s.remembered = s.rememberSize > 0 ? new P::Command[s.rememberSize] : nullptr;
  s.plat = &platform();
  s.net = &network;
  if (s.multi != nullptr && &network == s.multi) s.multi->setTimes(config.failoverMs, config.failbackMs);
  s.store = s.plat->store();
  s.updater = s.plat->updater();
  s.console = s.plat->console();
  uint32_t a = s.plat->random32(), b = s.plat->random32();
  snprintf(s.bootId, sizeof(s.bootId), "%08lx%04lx", (unsigned long)a, (unsigned long)(b & 0xffff));
  s.storeReady = s.store != nullptr && s.store->begin();
  restoreCommands();
  // The last restart (1.0.2): the breadcrumb the previous run left, and the chip's reason; the
  // boot count, the resets by kind and the crash loop kept in flash.
  readLastReset();
  countStart();
  startRecord();
  configureStore();
  if (s.cfg.ledPin >= 0) {
    pinMode(s.cfg.ledPin, OUTPUT);
    s.boardLedOn = false;
    setLed(false);
    onWrite("led_on", onBoardLed);
  }
  s.hasConnection = loadConnection();
  applyRotation();
  setUpStatus();
  if (s.cfg.log && s.cfg.showLogo) {
    printLogo(textOut());
    say("  IoTAPS Library v%s | %s | %s%s\n", IOTAPS_VERSION, s.plat->chip(), network.kind(),
        s.cfg.backgroundNetwork ? "" : " | network in loop()");
  }
  say("\nIoTAPS device: %s (%s, IoTAPS Library v%s, %s on %s)\n", s.hasConnection ? s.conn.name.c_str() : "not set up",
      s.cfg.firmware, IOTAPS_VERSION, network.kind(), s.plat->chip());
  if (s.lastResetPlanned != PLANNED_NONE) {
    say("Last restart: %s, asked for by the library (%s)\n", s.plat->resetReason().c_str(), plannedName(s.lastResetPlanned));
  } else if (s.lastResetKnown) {
    say("Last restart: %s, in step %s after %lu s (free memory %lu B)\n", s.plat->resetReason().c_str(),
        resetStepName(s.lastResetStep), s.lastResetUptimeS, s.lastResetHeap);
  }
  if (s.crashLoop > 1) say("Crash restarts in a row, each soon after starting: %lu\n", s.crashLoop);
  if (s.txLowered) {
    sayWarn("Brownout restarts in a row: the Wi-Fi now sends at most %u dBm. Check the power supply\n",
            (unsigned)TX_STEPS_DBM[s.txStep - 1]);
  } else if (s.txLimited) {
    say("The Wi-Fi sends at most %u dBm (lowered after brownout restarts)\n", (unsigned)TX_STEPS_DBM[s.txStep - 1]);
  }
  leaveCrashedUpdate();
  s.begunAt = millis();
  s.offlineSince = millis();
  s.trialTickAt = millis();
  if (!s.hasConnection && s.console == nullptr) {
    say("No connection compiled in, and this board cannot be set up over USB: fill in IoTAPSConfig\n");
  }
  sendReady();
  takeUpdateOutcome();
  if (s.hasConnection) {
    loadSavedWifi();
    if (needsWifi()) {
      startSetup();  // no Wi-Fi in the sketch and none saved
    } else {
      startNetwork();
    }
    // A trust bundle IoTAPS sent earlier goes first (1.0.2); the roots given are the other trust.
    s.trustUpdates = TAKES_TRUST_BUNDLES && signingKeysBuiltIn() && s.storeReady && s.store->keepsTrust() &&
                     network.trustUpdates();
    if (TAKES_TRUST_BUNDLES && s.trustUpdates) loadTrustBundle();
    s.trusted = (TAKES_TRUST_BUNDLES && s.bundleVersion > 0 && !endedBefore(s.bundleExpires) && useTrust(true)) ||
                useTrust(false);
    if (!s.trusted) {
      say("This network cannot verify the broker certificate with the root CA given: not connecting (see README, "
          "\"Root certificates on Wi-Fi modules\")\n");
    }
    s.statusTopic = P::siblingTopic(s.conn.topic, "status");
    s.commandTopic = P::siblingTopic(s.conn.topic, "commands/+");
    s.otaTopic = P::siblingTopic(s.conn.topic, "ota");
    s.setupTopic = P::siblingTopic(s.conn.topic, "config");
    if (rotates()) s.rotateTopic = P::siblingTopic(s.conn.topic, "rotate");
    if (takesWifiChanges()) s.wifiTopic = P::siblingTopic(s.conn.topic, "wifi");
    s.mqtt = newSession(MQTT_BUFFER);
    // Without trust there is no TLS client to give the session: it stays unconnected.
    if (s.trusted) s.mqtt->begin(s.conn.host.c_str(), s.conn.port, network.secure());
    s.mqtt->onMessage(onMessage);
    snprintf(s.session, sizeof(s.session), "%s-%lu", s.bootId, s.connectCount);
    s.mqtt->setOptions(s.cfg.keepAliveSeconds, s.cfg.replyTimeoutMs);
  }
  s.started = true;
  s.netState = computeState();
  s.netBeatAt = millis();
  s.background = s.cfg.backgroundNetwork && s.plat->startTask(networkTask, nullptr);
  if (s.background) say("The network runs beside loop(): going offline never holds up the sketch\n");
  // Without a task the network runs inside run(): loop() is watched only when the sketch asks.
  if (!s.background && s.cfg.watchLoop && s.cfg.watchdogSeconds > 0) {
    s.watching = s.plat->watchTask(s.cfg.watchdogSeconds);
    if (s.watching) say("loop() is under a %u s watchdog: wait with IoTAPS.delay()\n", (unsigned)s.cfg.watchdogSeconds);
  }
}

void IoTAPSClass::run() {
  if (theState == nullptr || !theState->started) return;
  State &s = S();
  s.runCalls = s.runCalls + 1;  // not ++: deprecated on a volatile since C++20 (the ESP32 core's)
  s.runAtMs = millis() | 1;  // for the breadcrumb: the sketch is still calling (1.0.2)
  if (!s.background) {
    noteRunGap();
    networkStep();
  }
  sketchStep();
  String key, text;
  if (terminal.take(key, text)) virtualWrite(key.c_str(), text);
}

void IoTAPSClass::delay(unsigned long ms) {
  // A plain wait with a network task of its own, before begin(), and from inside a network step
  // (a hook that waits): the network is served elsewhere, or must not be entered twice.
  if (theState == nullptr || !theState->started || theState->background || theState->inNetworkStep) {
    ::delay(ms);
    return;
  }
  State &s = S();
  unsigned long start = millis();
  for (;;) {
    if (millis() - start >= ms) return;
    networkStep();
    s.lastRunAt = millis();  // the connection was served: not a gap
    unsigned long elapsed = millis() - start;
    if (elapsed >= ms) return;
    unsigned long left = ms - elapsed;
    ::delay(left < TASK_PAUSE_MS ? left : TASK_PAUSE_MS);
  }
}

bool IoTAPSClass::connected() const {
  if (theState == nullptr || !theState->online) return false;
  // Without a task the session can be asked directly (it is never asked from two places).
  return theState->background || (theState->mqtt != nullptr && theState->mqtt->connected());
}

bool IoTAPSClass::backgroundNetwork() const { return theState != nullptr && theState->background; }

String IoTAPSClass::deviceName() const { return theState != nullptr ? theState->conn.name : String(); }

String IoTAPSClass::deviceId() const { return theState != nullptr ? theState->conn.clientId : String(); }

void IoTAPSClass::log(IoTAPSLogLevel level, const char *text) {
  if (text == nullptr) return;
  if (theState != nullptr && theState->cfg.log) textOut().println(text);
  // One line each: a newline in the text starts another.
  for (const char *start = text; *start;) {
    const char *end = strchr(start, '\n');
    size_t length = end != nullptr ? (size_t)(end - start) : strlen(start);
    queueLog(level, 'S', start, length);
    if (end == nullptr) break;
    start = end + 1;
  }
}

void IoTAPSClass::logf(IoTAPSLogLevel level, const char *format, ...) {
  char line[256];
  va_list args;
  va_start(args, format);
  vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  log(level, line);
}

void IoTAPSClass::virtualWriteNow(IoTAPSVirtualPin pin, const IoTAPSValue &value) {
  virtualWriteNow(pinKey(pin).c_str(), value);
}

void IoTAPSClass::virtualWriteNow(const char *key, const IoTAPSValue &value) {
  virtualWrite(key, value);
  if (theState != nullptr) S().urgent = true;
}

void IoTAPSClass::virtualWrite(IoTAPSVirtualPin pin, const IoTAPSValue &value) { virtualWrite(pinKey(pin).c_str(), value); }

void IoTAPSClass::virtualWrite(const char *key, const IoTAPSValue &value) {
  State &s = S();
  if (!P::validKey(key)) {
    say("virtualWrite: \"%s\" is not a datastream key (V0-V255 or letters, digits, _ . -)\n", key);
    return;
  }
  if (value.kind() == IoTAPSValue::Decimal && !isfinite(value.decimal())) {
    say("virtualWrite: %s is not a number; not sent\n", key);
    return;
  }
  Guard guard;
  if (s.grouping) {
    JsonObject group = s.groupDoc.as<JsonObject>();
    if (group.isNull()) group = s.groupDoc.to<JsonObject>();
    if (group[key].isNull() && group.size() >= P::MAX_METRICS) {
      say("virtualWrite: a group holds at most %u values; %s dropped\n", (unsigned)P::MAX_METRICS, key);
      return;
    }
    addValue(group, key, value);
    return;
  }
  if (defines.console != nullptr && s.cfg.console) {
    // The console's `datastreams`: the latest value of up to 32 keys.
    JsonObject written = s.written.as<JsonObject>();
    if (written.isNull()) written = s.written.to<JsonObject>();
    if (!written[key].isNull() || written.size() < 32) addValue(written, key, value);
  }
  JsonObject all = s.metrics.as<JsonObject>();
  if (all.isNull()) all = s.metrics.to<JsonObject>();
  // A value written by a command handler confirms the command: it goes out at once.
  if (s.inHandler) s.urgent = true;
  if (!all[key].isNull()) {
    addValue(all, key, value);
    return;
  }
  // Offline, the latest value of up to four envelopes' worth of keys is kept.
  if (all.size() >= MAX_WAITING_KEYS) {
    say("virtualWrite: too many keys waiting to be sent; %s dropped\n", key);
    return;
  }
  addValue(all, key, value);
}

void IoTAPSClass::beginGroup() {
  time_t now = currentTime();
  beginGroup(now >= P::CLOCK_VALID_AFTER ? (unsigned long long)now * 1000ULL : 0ULL);
}

void IoTAPSClass::beginGroup(unsigned long long epochMs) {
  State &s = S();
  if (s.grouping) endGroup();  // a group left open ends where the next begins
  Guard guard;
  s.groupStep = groupStepOf;
  s.grouping = true;
  s.groupAtMs = epochMs;
  s.groupDoc.clear();
}

void IoTAPSClass::endGroup() {
  State &s = S();
  String values;
  unsigned long long at;
  {
    Guard guard;
    if (!s.grouping) return;
    s.grouping = false;
    at = s.groupAtMs;
    JsonObject group = s.groupDoc.as<JsonObject>();
    if (!group.isNull() && group.size() > 0) serializeJson(group, values);
    s.groupDoc.clear();
  }
  if (values.length() == 0) return;
  // The time as digits (newlib-nano's printf has no %llu).
  char digits[24];
  size_t n = 0;
  do {
    digits[n++] = (char)('0' + (int)(at % 10ULL));
    at /= 10ULL;
  } while (at > 0 && n < sizeof(digits));
  String head;
  while (n > 0) head += digits[--n];
  head += ' ';
  Guard guard;
  if (s.groupCount >= MAX_GROUPS) {
    say("endGroup: %u groups wait already; the oldest is dropped\n", (unsigned)MAX_GROUPS);
    for (uint8_t i = 1; i < s.groupCount; i++) {
      s.groups[i - 1] = s.groups[i];
      s.groupSequences[i - 1] = s.groupSequences[i];
    }
    s.groupCount--;
  }
  s.groupSequences[s.groupCount] = 0;
  s.groups[s.groupCount++] = head + values;
}

void IoTAPSClass::setAttribute(const char *name, const String &value) {
  State &s = S();
  if (!P::validKey(name)) return;
  Guard guard;
  JsonObject attrs = s.attributes.as<JsonObject>();
  if (attrs.isNull()) attrs = s.attributes.to<JsonObject>();
  if (attrs[name].isNull() && attrs.size() >= P::MAX_ATTRIBUTES - BUILT_IN_ATTRIBUTES) {
    say("setAttribute: at most %u attributes of your own; %s not sent\n",
        (unsigned)(P::MAX_ATTRIBUTES - BUILT_IN_ATTRIBUTES), name);
    return;
  }
  attrs[name] = P::cleanText(value, P::MAX_ATTRIBUTE);
  s.attributesDue = true;
}

void IoTAPSClass::onWrite(IoTAPSVirtualPin pin, IoTAPSWriteHandler handler) { onWrite(pinKey(pin).c_str(), handler); }

void IoTAPSClass::onWrite(const char *key, IoTAPSWriteHandler handler) {
  State &s = S();
  if (s.handlerCount == MAX_HANDLERS) {
    say("onWrite: at most %u handlers; %s not added\n", (unsigned)MAX_HANDLERS, key);
    return;
  }
  s.handlers[s.handlerCount].key = key;
  s.handlers[s.handlerCount].handler = handler;
  s.handlerCount++;
}

void IoTAPSClass::syncVirtual(IoTAPSVirtualPin pin) { syncVirtual(pinKey(pin).c_str()); }

void IoTAPSClass::syncVirtual(const char *key) {
  State &s = S();
  for (size_t i = 0; i < s.rememberedCount; i++) {
    if (s.remembered[i].key == key) {
      dispatch(s.remembered[i]);
      return;
    }
  }
}

void IoTAPSClass::syncAll() {
  if (theState == nullptr) return;
  Guard guard;
  S().syncWanted = true;
}
void IoTAPSClass::onSetup(IoTAPSSetupHandler handler) { (void)handler; }
// -- Events, widget properties, metadata, local time and viewers ------------------------------
IoTAPSMetadataRegistrar *IoTAPSMetadataRegistrar::head = nullptr;
IoTAPSMetadataRegistrar::IoTAPSMetadataRegistrar(const char *field, void (*handler)(const IoTAPSParam &))
    : field(field), handler(handler), next(head) {
  head = this;
  extrasRegisteredMeta = true;
  extrasHooks = &EXTRAS_HOOKS;  // the state is made later, on first use
}
IoTAPSEventRegistrar::IoTAPSEventRegistrar(Event event, void (*handler)(), bool viewer)
    : event(event), handler(handler), next(head) {
  head = this;
  if (viewer) {
    extrasRegisteredViewer = true;
    extrasHooks = &EXTRAS_HOOKS;
  }
}
String IoTAPSClass::pinKeyOf(IoTAPSVirtualPin pin) { return pinKey(pin); }
bool IoTAPSClass::logEvent(const char *code, const char *text) {
  if (code == nullptr) return false;
  return queueEventMessage("log", code, text);
}
bool IoTAPSClass::resolveEvent(const char *code) {
  if (code == nullptr) return false;
  return queueEventMessage("resolve", code, nullptr);
}
bool IoTAPSClass::resolveAllEvents() { return queueEventMessage("resolve_all", nullptr, nullptr); }
void IoTAPSClass::setProperty(IoTAPSVirtualPin pin, const char *property, const IoTAPSValue &value) {
  setPropertyList(pinKey(pin).c_str(), property, {value});
}
void IoTAPSClass::setProperty(const char *key, const char *property, const IoTAPSValue &value) {
  setPropertyList(key, property, {value});
}
void IoTAPSClass::setPropertyList(const char *key, const char *property, std::initializer_list<IoTAPSValue> values) {
  // The properties IoTAPS takes (contracts/device_messages.py) and their longest text.
  static const char *const NAMES[] = {"label", "color", "disabled", "hidden", "on_label", "off_label", "menu_labels"};
  static const uint8_t LIMITS[] = {60, 7, 0, 0, 40, 40, 40};
  int which = -1;
  for (int i = 0; property != nullptr && i < 7; i++) {
    if (strcmp(property, NAMES[i]) == 0) which = i;
  }
  if (!P::validKey(key) || which < 0 || values.size() == 0) {
    say("setProperty: \"%s\" is not a widget property of a datastream key\n", property != nullptr ? property : "");
    return;
  }
  if (!deviceScheme()) {
    say("Widget properties need the device ID login (the device's Connect tab)\n");
    return;
  }
  JsonDocument value;
  if (which == 2 || which == 3) {
    const IoTAPSValue &first = *values.begin();
    value.set(first.kind() == IoTAPSValue::Text ? first.text() == "true" || first.text() == "1"
              : first.kind() == IoTAPSValue::Decimal ? first.decimal() != 0
                                                      : first.integer() != 0);
  } else if (which == 6) {
    // Up to 16 labels of 40 characters, and at most 256 characters as JSON (what IoTAPS takes).
    JsonArray labels = value.to<JsonArray>();
    for (const IoTAPSValue &item : values) {
      if (labels.size() >= 16) break;
      String text;
      item.appendTo(text);
      labels.add(P::cleanText(text, LIMITS[which]));
      if (measureJson(labels) > 256) {
        labels.remove(labels.size() - 1);
        break;
      }
    }
  } else {
    String text;
    values.begin()->appendTo(text);
    value.set(which == 1 ? text : P::cleanText(text, LIMITS[which]));
  }
  Extras &x = useExtras();
  bool full = false;
  {
    Guard guard;
    JsonObject all = x.props.as<JsonObject>();
    if (all.isNull()) all = x.props.to<JsonObject>();
    full = all[key].isNull() && all.size() >= MAX_PROPERTY_KEYS;
    if (!full) {
      JsonObject props = all[key].is<JsonObject>() ? all[key].as<JsonObject>() : all[key].to<JsonObject>();
      props[property] = value;
    }
  }
  if (full) say("setProperty: %u keys wait already; %s not sent\n", (unsigned)MAX_PROPERTY_KEYS, key);
}
void IoTAPSClass::syncMetadata() {
  Extras &x = useExtras();
  extrasUsedMeta = true;
  Guard guard;
  x.metaFresh = true;
  x.metaResubscribe = true;
}
void IoTAPSClass::setMetadata(const char *field, const IoTAPSValue &value) {
  if (!P::validMetadataKey(field)) {
    say("setMetadata: \"%s\" is not a metadata field (lower case letters, digits and _)\n", field != nullptr ? field : "");
    return;
  }
  if (!deviceScheme()) {
    say("Metadata needs the device ID login (the device's Connect tab)\n");
    return;
  }
  Extras &x = useExtras();
  Guard guard;
  if (!wantMeta()) {
    extrasUsedMeta = true;
    x.metaResubscribe = true;  // hear IoTAPS's copy before sending the whole set
  }
  JsonObject pending = x.metaPending.as<JsonObject>();
  if (pending.isNull()) pending = x.metaPending.to<JsonObject>();
  switch (value.kind()) {
    case IoTAPSValue::Boolean:
      pending[field] = value.integer() != 0;
      break;
    case IoTAPSValue::Integer:
      P::putInteger(pending, field, value.integer());
      break;
    case IoTAPSValue::Decimal:
      pending[field] = value.decimal();
      break;
    default:
      pending[field] = P::cleanText(value.text(), 256);
  }
}
// The zone and rule the config gave; the first call asks for the config again when it came before.
void timeRule(String &zone, String &rule) {
  Extras &x = useExtras();
  Guard guard;
  if (!x.timeAsked && x.tzRule.length() == 0) x.configResubscribe = true;
  x.timeAsked = true;
  zone = x.tzName.length() > 0 ? x.tzName : String("UTC");
  rule = x.tzRule.length() > 0 ? x.tzRule : String("UTC0");
}
IoTAPSLocalTime IoTAPSClass::localTime() const {
  IoTAPSLocalTime out;
  String zone, rule;
  timeRule(zone, rule);
  time_t now = currentTime();
  if (now < P::CLOCK_VALID_AFTER) return out;
  long offset = 0;
  bool dst = false;
  P::tzOffset(rule.c_str(), (long long)now, offset, dst);  // a rule it cannot read: UTC
  long long local = (long long)now + offset;
  long days = (long)(local / 86400LL);
  long seconds = (long)(local % 86400LL);
  if (seconds < 0) {
    seconds += 86400;
    days--;
  }
  unsigned month, day;
  P::civilFromDays(days, out.year, month, day);
  out.month = (int)month;
  out.day = (int)day;
  out.hour = (int)(seconds / 3600);
  out.minute = (int)(seconds / 60 % 60);
  out.second = (int)(seconds % 60);
  out.weekday = (int)(((days % 7) + 10) % 7) + 1;  // 1970-01-01, day 0, was a Thursday (4)
  out.utcOffsetSeconds = offset;
  out.dst = dst;
  out.utc = now;
  out.valid = true;
  return out;
}
String IoTAPSClass::timeZone() const {
  String zone, rule;
  timeRule(zone, rule);
  return zone;
}
bool IoTAPSClass::viewerConnected() {
  Extras &x = useExtras();
  if (!wantViewer()) {
    extrasUsedViewer = true;
    Guard guard;
    x.viewerSubscribe = true;
  }
  return connected() && x.viewer;
}

IoTAPSState IoTAPSClass::state() const {
  if (theState == nullptr || !theState->started) return IOTAPS_STATE_IDLE;
  return (IoTAPSState)theState->netState;
}

const char *IoTAPSClass::stateName() const { return stateName(state()); }

const char *IoTAPSClass::stateName(IoTAPSState value) { return value < 7 ? STATE_NAMES[value] : "unknown"; }

void IoTAPSClass::onStateChange(std::function<void(IoTAPSState)> handler) { S().stateHandler = handler; }

IoTAPSConsole &IoTAPSClass::console() {
  static IoTAPSConsole commands;
  return commands;
}

bool IoTAPSConsole::addCommand(const char *name, IoTAPSCommandHandler handler, const char *help) {
  State &s = S();
  size_t length = name != nullptr ? strlen(name) : 0;
  bool valid = length > 0 && length <= 24;
  for (size_t i = 0; valid && i < length; i++) valid = isalnum((unsigned char)name[i]) || name[i] == '-' || name[i] == '_';
  for (const char *taken : BUILT_INS) valid = valid && strcmp(taken, name) != 0;
  for (uint8_t i = 0; valid && i < s.commandCount; i++) valid = strcmp(s.commands[i].name, name) != 0;
  if (!valid || !handler || s.commandCount >= MAX_COMMANDS) {
    textOut().print("IoTAPS.console().addCommand: \"");
    textOut().print(name != nullptr ? name : "");
    textOut().println("\" not added (letters, digits, - and _; not a built-in; 8 at most)");
    return false;
  }
  s.commands[s.commandCount++] = {name, handler, help != nullptr ? help : ""};
  return true;
}

size_t IoTAPSConsole::write(uint8_t c) { return consoleOut().write(c); }

size_t IoTAPSConsole::write(const uint8_t *buffer, size_t size) { return consoleOut().write(buffer, size); }

// Read by the network's turn only between steps; an unsigned long and a byte need no lock.
void IoTAPSClass::setConfigTimeout(unsigned long ms) {
  State &s = S();
  s.cfg.configTimeoutMs = ms;
  s.configTimeoutChosen = true;
}

void IoTAPSClass::setConfigSkipLimit(uint8_t windows) {
  State &s = S();
  s.cfg.configSkipLimit = windows;
  s.configSkipChosen = true;
}
// Sends what is queued and says goodbye first. With a network task the task does that (for up
// to RESTART_WAIT_MS); then the board restarts either way.
void IoTAPSClass::restart() {
  State &s = S();
  if (s.plat == nullptr) s.plat = &platform();
  if (!s.started) restartNow(PLANNED_RESTART);
  request([](State &st) { st.restartWanted = true; });
  unsigned long asked = millis();
  while (s.background && millis() - asked < RESTART_WAIT_MS) ::delay(10);
  restartNow(PLANNED_RESTART);
}
#endif
