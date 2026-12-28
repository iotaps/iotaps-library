// ESP32 and ESP8266: the board (NVS or LittleFS, the Update class, restart, memory), the
// serial console of setup protocol 1, and the board's Wi-Fi with the core's TLS client.
// Stored in NVS ("iotaps") on ESP32 and LittleFS on ESP8266.
#define IOTAPS_LIBRARY_SOURCE  // IoTAPS.h: this is the library, not a sketch
#if defined(ESP32) || defined(ESP8266)
#include "../../IoTAPS.h"
#include "EspWifi.h"
// A Wi-Fi change's sealed password (1.0.2): PSA on the ESP32 from core 4 (mbedTLS 4), BearSSL on
// the ESP8266; older ESP32 cores take no Wi-Fi changes.
#if defined(ESP32) && defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 4
#include "BleCrypto.h"
#define IOTAPS_ESP_AEAD EspBleCrypto
#elif defined(ESP8266)
#include "BearAead.h"
#define IOTAPS_ESP_AEAD BearAead
#endif
#if defined(ESP32)
#include <Preferences.h>
#include <nvs.h>
#include <Update.h>
#include <esp_freertos_hooks.h>
#include <esp_idf_version.h>
#include <esp_ota_ops.h>
#if ESP_IDF_VERSION_MAJOR >= 5
#include <esp_app_desc.h>
#endif
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <soc/soc_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#else
#include <Updater.h>

#include "LittleFsStore.h"
#endif

namespace iotaps {
namespace {

#if defined(ESP32)
// Readings kept offline in NVS, which every ESP32 build already carries (LittleFS would
// need a file system partition and some 30 KB of flash): 8 keys of up to 1 KB in a namespace of
// their own, so at most 8 KB of the 20 KB default NVS partition.
class EspNvsLog : public LogFiles {
 public:
  bool begin() { return prefs_.begin("iotaps-log", false); }
  uint8_t segments() const override { return 8; }
  size_t capacity() const override { return 8 * 1024; }
  bool load(uint8_t segment, String &text) override {
    char key[3] = {'s', (char)('0' + segment), 0};
    text = prefs_.getString(key, "");
    return true;
  }
  bool save(uint8_t segment, const String &text) override {
    char key[3] = {'s', (char)('0' + segment), 0};
    if (text.length() == 0) {
      prefs_.remove(key);
      return true;
    }
    return prefs_.putString(key, text) == text.length();
  }
  bool loadMeta(String &json) override {
    json = prefs_.getString("meta", "");
    return json.length() > 0;
  }
  bool saveMeta(const String &json) override { return prefs_.putString("meta", json) == json.length(); }

 private:
  Preferences prefs_;
};

class EspStore : public Store {
 public:
  bool begin() override {
    logReady_ = log_.begin();
    return prefs_.begin("iotaps", false);
  }
  LogFiles *logFiles() override { return logReady_ ? &log_ : nullptr; }
  bool loadRotation(String &json) override {
    json = prefs_.getString("rotation", "");
    return json.length() > 0;
  }
  bool saveRotation(const String &json) override { return prefs_.putString("rotation", json) == json.length(); }
  bool loadWifi(String &json) override {
    json = prefs_.getString("wifi", "");
    return json.length() > 0;
  }
  bool saveWifi(const String &json) override {
    if (json.length() == 0) {
      prefs_.remove("wifi");
      return true;
    }
    return prefs_.putString("wifi", json) == json.length();
  }
  bool loadConnection(String &json) override { return loadBlob("connection", json); }
  bool saveConnection(const String &json) override {
    return prefs_.putBytes("connection", json.c_str(), json.length()) == json.length();
  }
  void forgetConnection() override { prefs_.remove("connection"); }
  bool takeOtaOutcome(String &id, String &status) override {
    if (!prefs_.isKey("ota_id")) return false;
    id = prefs_.getString("ota_id", "");
    status = prefs_.getString("ota_status", "");
    prefs_.remove("ota_id");
    prefs_.remove("ota_status");
    return true;
  }
  void saveOtaOutcome(const String &id, const String &status) override {
    prefs_.putString("ota_id", id);
    prefs_.putString("ota_status", status);
  }
  bool loadCommands(String &json) override {
    if (!prefs_.isKey("commands")) return false;
    json = prefs_.getString("commands", "");
    return json.length() > 0;
  }
  bool saveCommands(const String &json) override { return prefs_.putString("commands", json) == json.length(); }
  bool loadStats(String &json) override {
    if (!prefs_.isKey("stats")) return false;
    json = prefs_.getString("stats", "");
    return json.length() > 0;
  }
  bool saveStats(const String &json) override { return prefs_.putString("stats", json) == json.length(); }
  // A trust bundle from IoTAPS (1.0.2, up to about 6 KB): kept only while NVS keeps a page and 2 KB
  // more free, so the readings kept offline, the commands and the counters still find room.
  bool keepsTrust() const override { return true; }
  bool loadTrust(String &json) override { return loadBlob("trust", json); }
  bool saveTrust(const String &json) override {
    nvs_stats_t stats;
    if (nvs_get_stats(nullptr, &stats) != ESP_OK) return false;
    long room = ((long)stats.free_entries - NVS_PAGE_ENTRIES) * 32 + (long)prefs_.getBytesLength("trust");
    if ((long)json.length() + 2048 > room) return false;
    return prefs_.putBytes("trust", json.c_str(), json.length()) == json.length();
  }

 private:
  static const long NVS_PAGE_ENTRIES = 126;  // 32-byte entries in one 4 KB page
  bool loadBlob(const char *key, String &json) {
    size_t length = prefs_.getBytesLength(key);
    if (length == 0) return false;
    char *buffer = (char *)malloc(length + 1);
    if (buffer == nullptr) return false;
    prefs_.getBytes(key, buffer, length);
    buffer[length] = '\0';
    json = buffer;
    free(buffer);
    return true;
  }
  Preferences prefs_;
  EspNvsLog log_;
  bool logReady_ = false;
};
#else
class EspStore : public LittleFsStore {};
#endif

class EspUpdater : public Updater {
 public:
  size_t space() override {
#if defined(ESP32)
    return ESP.getFreeSketchSpace();
#else
    return ESP.getFreeSketchSpace();
#endif
  }
  bool begin(size_t size, String &why) override {
    if (Update.begin(size)) return true;
    why = error();
    return false;
  }
  bool write(const uint8_t *data, size_t length, String &why) override {
    if (Update.write(const_cast<uint8_t *>(data), length) == length) return true;
    why = error();
    return false;
  }
  bool end(String &why) override {
    if (Update.end()) return true;
    why = error();
    return false;
  }
  // The image is never complete here (the core holds the last bytes back), so ending it
  // without forcing throws it away on both chips.
  void abort() override {
#if defined(ESP32)
    Update.abort();
#else
    Update.end(false);
#endif
  }
#if defined(ESP32)
  // The app rollback of ESP-IDF (1.0.2; Arduino-ESP32 builds its bootloaders with it): an update
  // starts as PENDING_VERIFY, and its bootloader goes back to the previous app when it restarts
  // before it is marked valid. Without a bootloader that does, no start is a trial.
  bool trialBoot() override {
    esp_ota_img_states_t state;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
  }
  void confirm() override { esp_ota_mark_app_valid_cancel_rollback(); }
  // Restarts into the previous app when there is one; returns only when there is none.
  bool rollBack() override { return esp_ota_mark_app_invalid_rollback_and_reboot() == ESP_OK; }
  // The other app slot holds the image the bootloader gave up (aborted or marked invalid).
  bool rolledBack() override {
    const esp_partition_t *invalid = esp_ota_get_last_invalid_partition();
    const esp_partition_t *other = esp_ota_get_next_update_partition(nullptr);
    return invalid != nullptr && other != nullptr && invalid->address == other->address;
  }
  String imageId() override {
#if ESP_IDF_VERSION_MAJOR >= 5
    const esp_app_desc_t *app = esp_app_get_description();
#else
    const esp_app_desc_t *app = esp_ota_get_app_description();
#endif
    char hex[17];
    for (int i = 0; i < 8; i++) snprintf(hex + 2 * i, 3, "%02x", app->app_elf_sha256[i]);
    return String(hex);
  }
#endif

 private:
  String error() {
#if defined(ESP32)
    return String(Update.errorString());
#else
    return Update.getErrorString();
#endif
  }
};

#if defined(ESP32)
// The library's breadcrumb (ResetRecord.h, 1.0.2): RTC memory, which a reset, a watchdog and a
// panic leave as it was.
RTC_NOINIT_ATTR ResetRecord rtcRecord;
#else
// The ESP8266's RTC user memory is 128 blocks of 4 bytes; the library takes the last 8, so a
// sketch's own use from block 0 (deep-sleep counters, WiFi.shutdown()) does not meet it.
const uint32_t RTC_RECORD_BLOCK = 128 - sizeof(ResetRecord) / 4;
#endif

#if defined(ESP32)
// CPU load, an estimate: the idle task's hook counts how often each core is idle; the highest
// rate seen is taken as 100 % idle. Early readings (before the board was ever idle) read low.
volatile uint32_t idleTicks[2] = {0, 0};
bool idleCore0() {
  idleTicks[0] = idleTicks[0] + 1;  // C++20 deprecates ++ on a volatile
  return true;
}
bool idleCore1() {
  idleTicks[1] = idleTicks[1] + 1;  // C++20 deprecates ++ on a volatile
  return true;
}
#endif

class EspPlatform : public Platform {
 public:
  const char *chip() override {
#if defined(ESP32)
    return CONFIG_IDF_TARGET;
#else
    return "esp8266";
#endif
  }
  String resetReason() override {
#if defined(ESP32)
    switch (esp_reset_reason()) {
      case ESP_RST_POWERON: return "Power on";
      case ESP_RST_SW: return "Software restart";
      case ESP_RST_PANIC: return "Exception";
      case ESP_RST_INT_WDT: return "Interrupt watchdog";
      case ESP_RST_TASK_WDT: return "Task watchdog";
      case ESP_RST_WDT: return "Watchdog";
      case ESP_RST_BROWNOUT: return "Brownout";
      case ESP_RST_DEEPSLEEP: return "Deep sleep";
      case ESP_RST_EXT: return "External reset";
      default: return "Unknown";
    }
#else
    return ESP.getResetReason();
#endif
  }
  long freeHeap() override { return (long)ESP.getFreeHeap(); }
#if defined(ESP32)
  long cpuMhz() override { return (long)getCpuFrequencyMhz(); }
  long minFreeHeap() override { return (long)ESP.getMinFreeHeap(); }
  long flashSize() override { return (long)ESP.getFlashChipSize(); }
  long psramSize() override { return (long)ESP.getPsramSize(); }
#if SOC_TEMP_SENSOR_SUPPORTED
  float chipTempC() override { return temperatureRead(); }
#endif
  float cpuLoadPct() override {
    if (!hooked_) {
      hooked_ = esp_register_freertos_idle_hook_for_cpu(idleCore0, 0) == ESP_OK;
#if !CONFIG_FREERTOS_UNICORE
      hooked_ = hooked_ && esp_register_freertos_idle_hook_for_cpu(idleCore1, 1) == ESP_OK;
#endif
      lastTicks_ = idleTicks[0] + idleTicks[1];
      lastAt_ = millis();
      return NAN;
    }
    unsigned long now = millis();
    uint32_t ticks = idleTicks[0] + idleTicks[1];
    float rate = now > lastAt_ ? (float)(ticks - lastTicks_) / (float)(now - lastAt_) : 0;
    lastTicks_ = ticks;
    lastAt_ = now;
    if (rate > maxRate_) maxRate_ = rate;
    if (maxRate_ <= 0) return NAN;
    float load = 100.0f * (1.0f - rate / maxRate_);
    return load < 0 ? 0 : load > 100 ? 100 : load;
  }
#else
  long cpuMhz() override { return (long)ESP.getCpuFreqMHz(); }
  long flashSize() override { return (long)ESP.getFlashChipRealSize(); }
#endif
  long largestBlock() override {
#if defined(ESP32)
    return (long)ESP.getMaxAllocHeap();
#else
    return (long)ESP.getMaxFreeBlockSize();
#endif
  }
  // Where a board is about to fail (1.0.2): the Wi-Fi driver and lwIP cannot get their buffers.
  // The ESP8266's are IoTAPS's "critical" health levels; the ESP32 needs more for its Wi-Fi stack.
#if defined(ESP32)
  long heapFloor() override { return 16 * 1024; }
  long blockFloor() override { return 8 * 1024; }
#else
  long heapFloor() override { return 6 * 1024; }
  long blockFloor() override { return 3 * 1024; }
#endif
  uint32_t random32() override {
#if defined(ESP32)
    return esp_random();
#else
    return ESP.random();
#endif
  }
  void restart() override { ESP.restart(); }
  bool keepsResetRecord() override { return true; }
  void loadResetRecord(ResetRecord &record) override {
#if defined(ESP32)
    memcpy(&record, &rtcRecord, sizeof(record));
#else
    ESP.rtcUserMemoryRead(RTC_RECORD_BLOCK, reinterpret_cast<uint32_t *>(&record), sizeof(record));
#endif
  }
  void saveResetRecord(const ResetRecord &record) override {
#if defined(ESP32)
    memcpy(&rtcRecord, &record, sizeof(record));
#else
    ESP.rtcUserMemoryWrite(RTC_RECORD_BLOCK, reinterpret_cast<uint32_t *>(const_cast<ResetRecord *>(&record)),
                           sizeof(record));
#endif
  }
  Stream *console() override {
    if (!consoleReady_) {
      // The console's connection message is one long line (the certificates are in it).
#if defined(ESP32)
      Serial.flush();
      Serial.end();
      Serial.setRxBufferSize(4096);
      Serial.begin(115200);
#else
      Serial.setRxBufferSize(1024);
#endif
      consoleReady_ = true;
    }
    return &Serial;
  }
  Store *store() override { return &store_; }
  Updater *updater() override { return &updater_; }
  SetupPortal *setupPortal() override { return wifiSetupPortal(); }
#if defined(ESP32)
  SetupPortal *bleSetupPortal() override { return iotaps::bleSetupPortal(); }
#endif
#if defined(IOTAPS_ESP_AEAD)
  BleAead *aead() override {
    static IOTAPS_ESP_AEAD cipher;  // made on the first Wi-Fi change
    return &cipher;
  }
#endif
  // Between two network steps and in long loops (an update's download): lets the RTOS run. On
  // the ESP32 a yield never lets the idle task in, so every 100 ms the network sleeps one tick
  // and the idle task feeds the task watchdog (Library v1).
  void idle() override {
#if defined(ESP32)
    unsigned long now = millis();
    if (now - lastNap_ >= 100) {
      lastNap_ = now;
      vTaskDelay(1);
      return;
    }
#endif
    yield();
  }
#if defined(ESP32)
  // The network task: on core 0 beside the Wi-Fi stack, while loop() runs on core 1 (on a
  // single-core chip the two share the core and FreeRTOS switches between them).
  bool startTask(void (*body)(void *), void *arg) override {
    if (mutex_ == nullptr) mutex_ = xSemaphoreCreateRecursiveMutex();
    if (mutex_ == nullptr) return false;
    TaskHandle_t task = nullptr;
#if CONFIG_FREERTOS_UNICORE
    BaseType_t ok = xTaskCreate(body, "iotaps-net", TASK_STACK, arg, 1, &task);
#else
    BaseType_t ok = xTaskCreatePinnedToCore(body, "iotaps-net", TASK_STACK, arg, 1, &task, 0);
#endif
    return ok == pdPASS;
  }
  // Nothing waits on the network while it holds the lock, so a wait of seconds means a holder is
  // stuck: said once, then the wait goes on (the shared values are not safe without it; 1.0.2).
  void lock() override {
    if (mutex_ == nullptr) return;
    bool said = false;
    while (xSemaphoreTakeRecursive(mutex_, pdMS_TO_TICKS(LOCK_SAY_MS)) != pdTRUE) {
      if (!said) textOut().println("IoTAPS: waited 5 s for the library's lock; something holding it is stuck");
      said = true;
    }
  }
  void unlock() override {
    if (mutex_ != nullptr) xSemaphoreGiveRecursive(mutex_);
  }
  // The task watchdog: the calling task under it, and the watchdog made to restart the board
  // (Arduino's configuration only warns) after `seconds`, keeping the idle tasks it already
  // watched (1.0.2).
  bool watchTask(unsigned long seconds) override {
    uint32_t idle = 0;
#if CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0
    idle |= 1u << 0;
#endif
#if CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1
    idle |= 1u << 1;
#endif
#if ESP_IDF_VERSION_MAJOR >= 5
    esp_task_wdt_config_t config = {};
    config.timeout_ms = seconds * 1000UL;
    config.idle_core_mask = idle;
    config.trigger_panic = true;
    if (esp_task_wdt_reconfigure(&config) != ESP_OK && esp_task_wdt_init(&config) != ESP_OK) return false;
#else
    (void)idle;
    if (esp_task_wdt_init(seconds, true) != ESP_OK) return false;
#endif
    esp_err_t added = esp_task_wdt_add(nullptr);
    return added == ESP_OK || added == ESP_ERR_INVALID_ARG;  // already watched: fine
  }
  void feedWatchdog() override { esp_task_wdt_reset(); }
#endif

 private:
#if defined(ESP32)
  static const uint32_t TASK_STACK = 16384;  // a TLS handshake and an update's download
  static const uint32_t LOCK_SAY_MS = 5000;
  SemaphoreHandle_t mutex_ = nullptr;
  bool hooked_ = false;
  uint32_t lastTicks_ = 0;
  unsigned long lastAt_ = 0;
  float maxRate_ = 0;
  unsigned long lastNap_ = 0;
#endif
  bool consoleReady_ = false;
  EspStore store_;
  EspUpdater updater_;
};

}  // namespace

Platform &platform() {
  static EspPlatform board;
  return board;
}

Network *defaultNetwork() {
  static EspWifiNetwork wifi;
  return &wifi;
}

}  // namespace iotaps

#if defined(ESP32) && defined(CONFIG_APP_ROLLBACK_ENABLE)
// Arduino-ESP32 keeps a new app at once (initArduino) unless this says the sketch keeps it later
// (1.0.2): the library keeps it once it reached IoTAPS (EspUpdater::confirm), so a firmware that
// crashes before that goes back to the previous one. An app another updater installed (ArduinoOTA)
// is kept in IoTAPS.begin().
extern "C" bool verifyRollbackLater() { return true; }
#endif
#endif
