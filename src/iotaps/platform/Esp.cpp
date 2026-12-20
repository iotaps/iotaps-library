// ESP32 and ESP8266: the board (NVS or LittleFS, the Update class, restart, memory), the
// serial console of setup protocol 1, and the board's Wi-Fi with the core's TLS client.
// Stored in NVS ("iotaps") on ESP32 and LittleFS on ESP8266.
#define IOTAPS_LIBRARY_SOURCE  // IoTAPS.h: this is the library, not a sketch
#if defined(ESP32) || defined(ESP8266)
#include "../../IoTAPS.h"
#include "EspWifi.h"
#if defined(ESP32)
#include <Preferences.h>
#include <Update.h>
#include <esp_freertos_hooks.h>
#include <esp_system.h>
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
  bool loadConnection(String &json) override {
    size_t length = prefs_.getBytesLength("connection");
    if (length == 0) return false;
    char *buffer = (char *)malloc(length + 1);
    if (buffer == nullptr) return false;
    prefs_.getBytes("connection", buffer, length);
    buffer[length] = '\0';
    json = buffer;
    free(buffer);
    return true;
  }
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

 private:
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
// CPU load, an estimate: the idle task's hook counts how often each core is idle; the highest
// rate seen is taken as 100 % idle. Early readings (before the board was ever idle) read low.
volatile uint32_t idleTicks[2] = {0, 0};
bool idleCore0() {
  idleTicks[0]++;
  return true;
}
bool idleCore1() {
  idleTicks[1]++;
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
  uint32_t random32() override {
#if defined(ESP32)
    return esp_random();
#else
    return ESP.random();
#endif
  }
  void restart() override { ESP.restart(); }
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
  void lock() override {
    if (mutex_ != nullptr) xSemaphoreTakeRecursive(mutex_, portMAX_DELAY);
  }
  void unlock() override {
    if (mutex_ != nullptr) xSemaphoreGiveRecursive(mutex_);
  }
#endif

 private:
#if defined(ESP32)
  static const uint32_t TASK_STACK = 16384;  // a TLS handshake and an update's download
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
#endif
