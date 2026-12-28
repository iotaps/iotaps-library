// What the board was doing, kept where a reset does not clear it (RTC memory on ESP32 and
// ESP8266, uninitialised RAM on the Pico W): read at the next start, so the board can say why,
// where and when it last restarted (Library 1.0.2). A power cut clears it. Only the network's
// side writes it (its own task, or IoTAPS.run() without one): at each step and once a second.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace iotaps {

// Where the library was when it last wrote the record.
enum ResetStep : uint8_t {
  STEP_NONE = 0,
  STEP_START,      // begin() until the network starts
  STEP_WIFI,       // joining the network
  STEP_CLOCK,      // setting the clock
  STEP_CONNECT,    // DNS, TLS and the MQTT CONNECT
  STEP_SUBSCRIBE,  // the subscriptions
  STEP_ONLINE,     // connected and idle
  STEP_PUBLISH,    // a message waiting for the broker's acknowledgement
  STEP_OTA,        // an update's download
  STEP_SETUP,      // Wi-Fi setup open
  STEP_SKETCH,     // not a step of its own: the sketch stopped calling IoTAPS.run()
  STEP_BLUETOOTH,  // 1.0.3: the Bluetooth stack starting for setup (last, so 1.0.2's records read the same)
  STEP_COUNT
};

// Why the library restarted the board itself; PLANNED_NONE: it did not.
enum PlannedRestart : uint8_t {
  PLANNED_NONE = 0,
  PLANNED_RESTART,        // IoTAPS.restart(), the console's restart command
  PLANNED_UPDATE,         // into a new firmware
  PLANNED_SETUP,          // the setup button or forget-wifi
  PLANNED_CONSOLE,        // setup over USB (IOTAPS:CONFIG, WIFI, FORGET)
  PLANNED_TLS_MEMORY,     // TLS without memory for its handshake
  PLANNED_LOW_MEMORY,     // the heap stayed below its floor
  PLANNED_NETWORK_STUCK,  // the network task did not come round
  PLANNED_OFFLINE,        // offlineRestartMs
  PLANNED_ROLLBACK,       // a new firmware that crashed, back to the old one
  PLANNED_TRIAL,          // a new firmware that did not reach IoTAPS, back to the old one
  PLANNED_COUNT
};

struct ResetRecord {
  uint32_t magic;
  uint8_t version;
  uint8_t step;        // ResetStep
  uint8_t planned;     // PlannedRestart
  uint8_t background;  // 1: the network had a task of its own
  uint32_t uptimeS;    // when the record was last written, seconds since boot
  uint32_t runAtS;     // when the sketch last called IoTAPS.run()
  uint32_t freeHeap;
  uint32_t largestBlock;
  uint32_t begunAtS;   // when IoTAPS.begin() ran, seconds since boot (a crash loop counts from it)
  uint32_t check;
};
static_assert(sizeof(ResetRecord) == 32, "the ESP8266 keeps the record in 8 blocks of RTC memory");

const uint32_t RESET_MAGIC = 0x10A7B5C1u;
const uint8_t RESET_VERSION = 1;

inline uint32_t resetCheck(const ResetRecord &record) {
  const uint8_t *bytes = reinterpret_cast<const uint8_t *>(&record);
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < offsetof(ResetRecord, check); i++) hash = (hash ^ bytes[i]) * 16777619u;
  return hash;
}
inline void resetSeal(ResetRecord &record) {
  record.magic = RESET_MAGIC;
  record.version = RESET_VERSION;
  record.check = resetCheck(record);
}
inline bool resetValid(const ResetRecord &record) {
  return record.magic == RESET_MAGIC && record.version == RESET_VERSION && record.check == resetCheck(record) &&
         record.step < STEP_COUNT && record.planned < PLANNED_COUNT;
}

inline const char *resetStepName(uint8_t step) {
  static const char *const NAMES[STEP_COUNT] = {"unknown", "start", "wifi", "clock", "connect", "subscribe",
                                                 "online", "publish", "ota", "setup", "sketch", "bluetooth"};
  return step < STEP_COUNT ? NAMES[step] : "unknown";
}
inline const char *plannedName(uint8_t planned) {
  static const char *const NAMES[PLANNED_COUNT] = {"no", "restart", "update", "setup", "console", "tls_memory",
                                                    "low_memory", "network_stuck", "offline", "rollback", "trial"};
  return planned < PLANNED_COUNT ? NAMES[planned] : "no";
}

// The sketch stopped calling IoTAPS.run() while the network's own task kept writing: the sketch's
// loop() hung, not the library. Ten seconds, so a slow loop() is not taken for a hung one.
const uint32_t SKETCH_SILENT_S = 10;
inline uint8_t resetCulprit(const ResetRecord &record) {
  if (record.background && record.runAtS != 0 && record.uptimeS >= record.runAtS + SKETCH_SILENT_S) return STEP_SKETCH;
  return record.step;
}

}  // namespace iotaps
