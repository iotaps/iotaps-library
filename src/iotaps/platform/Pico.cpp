// Raspberry Pi Pico W / Pico 2 W (the arduino-pico core): the board (LittleFS, updates over
// the air through the core's Updater, restart, memory) and the CYW43 Wi-Fi with BearSSL.
// Choose a flash layout with a file system (Tools > Flash Size, e.g. "2MB (Sketch: 1MB, FS:
// 1MB)"): the connection, and an update while it downloads, are kept there.
#define IOTAPS_LIBRARY_SOURCE  // IoTAPS.h: this is the library, not a sketch
#if defined(ARDUINO_ARCH_RP2040) && !defined(ARDUINO_ARCH_MBED)
#include <Updater.h>
#include <WiFi.h>
#include <hardware/watchdog.h>
#include <pico/time.h>
#include <time.h>

#include "../../IoTAPS.h"
#include "BearAead.h"
#include "LittleFsStore.h"
#if defined(__FREERTOS)
#include <FreeRTOS.h>
#include <semphr.h>
#include <task.h>
#endif

extern uint8_t _FS_start;
extern uint8_t _FS_end;

// The reset reason, the breadcrumb and the watchdog need arduino-pico 6 (getResetReason(), the
// .uninitialized_data section and the watchdog the library was checked against).
#if defined(ARDUINO_PICO_MAJOR) && ARDUINO_PICO_MAJOR >= 6
#define IOTAPS_PICO_6 1
#else
#define IOTAPS_PICO_6 0
#endif

namespace iotaps {
namespace {

#if IOTAPS_PICO_6
// RAM the start-up code leaves as it was, so a watchdog or a software reset finds the record.
iotaps::ResetRecord picoRecord __attribute__((section(".uninitialized_data.iotaps_reset")));
#endif

// The core's Updater keeps errors as a message printed to a stream.
class StringPrint : public Print {
 public:
  String text;
  size_t write(uint8_t c) override {
    if (c != '\r' && c != '\n') text += (char)c;
    return 1;
  }
};

class PicoUpdater : public Updater {
 public:
  // The image is written to the file system and copied over the program at the next start.
  size_t space() override {
    size_t fs = (size_t)(&_FS_end - &_FS_start);
    return fs > 8192 ? fs - 8192 : 0;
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
  void abort() override { Update.end(false); }  // never complete here: the image is discarded

 private:
  String error() {
    StringPrint out;
    Update.printError(out);
    return out.text.length() > 0 ? out.text : String("error ") + String((int)Update.getError());
  }
};

class PicoPlatform : public Platform {
 public:
  const char *chip() override {
#if defined(PICO_RP2350)
    return "rp2350";
#else
    return "rp2040";
#endif
  }
  long freeHeap() override { return rp2040.getFreeHeap(); }
  // Where the CYW43 driver and lwIP cannot get their buffers (1.0.2); the largest block is not known.
  long heapFloor() override { return 16 * 1024; }
  long cpuMhz() override { return (long)(rp2040.f_cpu() / 1000000UL); }
  float chipTempC() override { return analogReadTemp(); }
#if defined(PICO_FLASH_SIZE_BYTES)
  long flashSize() override { return (long)PICO_FLASH_SIZE_BYTES; }
#endif
  uint32_t random32() override { return rp2040.hwrand32(); }
  void restart() override { rp2040.reboot(); }
#if IOTAPS_PICO_6
  // Why the chip last started, and the library's breadcrumb in RAM a reset leaves as it was
  // (arduino-pico 6 or later; 1.0.2).
  String resetReason() override {
    switch (rp2040.getResetReason()) {
      case RP2040::PWRON_RESET: return "Power on";
      case RP2040::RUN_PIN_RESET: return "Reset pin";
      case RP2040::SOFT_RESET: return "Software restart";
      case RP2040::WDT_RESET: return "Watchdog";
      case RP2040::DEBUG_RESET: return "Debugger";
      case RP2040::GLITCH_RESET: return "Power glitch";
      case RP2040::BROWNOUT_RESET: return "Brownout";
      default: return "Unknown";
    }
  }
  bool keepsResetRecord() override { return true; }
  void loadResetRecord(ResetRecord &record) override { memcpy(&record, &picoRecord, sizeof(record)); }
  void saveResetRecord(const ResetRecord &record) override { memcpy(&picoRecord, &record, sizeof(record)); }
#endif
  Stream *console() override { return &Serial; }
  Store *store() override { return &store_; }
  SetupPortal *setupPortal() override { return wifiSetupPortal(); }
  // A Wi-Fi change's sealed password (1.0.2): the core's BearSSL, as its TLS.
  BleAead *aead() override {
    static BearAead cipher;
    return &cipher;
  }
  Updater *updater() override { return hasFileSystem() ? &updater_ : nullptr; }
#if defined(__FREERTOS)
  // With FreeRTOS any task may use Wi-Fi: the network gets one of its own. Without it (bare
  // metal) only core 0 may, so the network runs inside IoTAPS.run() with bounded waits.
  bool startTask(void (*body)(void *), void *arg) override {
    if (mutex_ == nullptr) mutex_ = xSemaphoreCreateRecursiveMutex();
    if (mutex_ == nullptr) return false;
    TaskHandle_t task = nullptr;
    return xTaskCreate(body, "iotaps-net", 4096, arg, 1, &task) == pdPASS;  // 4096 words: 16 KB
  }
  // A wait of seconds means a holder is stuck: said once, then the wait goes on (1.0.2).
  void lock() override {
    if (mutex_ == nullptr) return;
    bool said = false;
    while (xSemaphoreTakeRecursive(mutex_, pdMS_TO_TICKS(5000)) != pdTRUE) {
      if (!said) textOut().println("IoTAPS: waited 5 s for the library's lock; something holding it is stuck");
      said = true;
    }
  }
  void unlock() override {
    if (mutex_ != nullptr) xSemaphoreGiveRecursive(mutex_);
  }
#endif
#if IOTAPS_PICO_6
  // The chip's watchdog lasts at most about 8 s, so it runs at 2 s, fed by a timer interrupt for
  // as long as feedWatchdog() keeps coming within `seconds` (1.0.2).
  bool watchTask(unsigned long seconds) override {
    watchWindowMs = seconds * 1000UL;
    watchDeadlineMs = millis() + watchWindowMs;
    if (!add_repeating_timer_ms(-500, feedWhileWatched, nullptr, &watchTimer)) return false;
    watchdog_enable(2000, true);
    return true;
  }
  void feedWatchdog() override { watchDeadlineMs = millis() + watchWindowMs; }
#endif

 private:
#if IOTAPS_PICO_6
  static bool feedWhileWatched(repeating_timer_t *) {
    if ((long)(watchDeadlineMs - millis()) > 0) watchdog_update();
    return true;
  }
  static volatile unsigned long watchDeadlineMs;
  static unsigned long watchWindowMs;
  static repeating_timer_t watchTimer;
#endif
#if defined(__FREERTOS)
  SemaphoreHandle_t mutex_ = nullptr;
#endif
  bool hasFileSystem() { return (size_t)(&_FS_end - &_FS_start) > 8192; }
  LittleFsStore store_;
  PicoUpdater updater_;
};
#if IOTAPS_PICO_6
volatile unsigned long PicoPlatform::watchDeadlineMs = 0;
unsigned long PicoPlatform::watchWindowMs = 0;
repeating_timer_t PicoPlatform::watchTimer;
#endif

#if defined(PICO_CYW43_SUPPORTED) || defined(ARDUINO_RASPBERRY_PI_PICO_W) || defined(ARDUINO_RASPBERRY_PI_PICO_2W)
}  // namespace
}  // namespace iotaps
#include "WifiScan.h"
namespace iotaps {
namespace {
class PicoWifi : public Network {
 public:
  static const unsigned long RETRY_MS = 30000;
  const char *kind() const override { return "wifi"; }
  bool needsSsid() const override { return true; }
  void configure(const char *ssid, const char *password) override {
    ssid_ = ssid;
    password_ = password;
  }
  void begin() override {
#if defined(ARDUINO_PICO_MAJOR) && ARDUINO_PICO_MAJOR >= 6
    // The setup hotspot stays up while the board tries a network sent from it (1.0.2): in AP+STA
    // beginNoBlock() takes the station down itself, and a disconnect() or WIFI_STA here would end
    // the hotspot at the next join.
    if (WiFi.getMode() == WIFI_AP_STA) {
      started_ = false;
      return;
    }
#endif
    if (started_) WiFi.disconnect();
    WiFi.mode(WIFI_STA);
    started_ = false;  // a new network (Wi-Fi setup) is joined at the next step (1.0.2)
  }
  bool step(unsigned long now) override {
    int status = WiFi.status();
    if (status == WL_CONNECTED) {
      wasUp_ = true;
      return true;
    }
    if (wasUp_) {
      wasUp_ = false;
      lastReason_ = statusName(status);
    }
    if (!started_ || now - startedAt_ >= RETRY_MS) {
#if defined(ARDUINO_PICO_MAJOR) && ARDUINO_PICO_MAJOR >= 6
      // beginNoBlock() takes the station down itself and leaves the setup hotspot running; a
      // disconnect() first would leave the core in hotspot mode, where begin() restarts the
      // hotspot under the home network's name (1.0.2).
#else
      if (started_) WiFi.disconnect();
#endif
      WiFi.beginNoBlock(ssid_.c_str(), password_.c_str());
      started_ = true;
      startedAt_ = now;
    }
    return false;
  }
  void reset() override {
    tls_.stop();
    WiFi.disconnect();
    started_ = false;
    wasUp_ = false;
  }
  bool linkUp() override { return WiFi.status() == WL_CONNECTED; }
  // The driver gives no reason code: what its status says (1.0.2).
  String downReason() override {
    int status = WiFi.status();
    return status != WL_CONNECTED ? String(statusName(status)) : String(lastReason_);
  }
#if defined(ARDUINO_PICO_MAJOR) && ARDUINO_PICO_MAJOR >= 6
  // The CYW43 makes one attempt per join and says how it ended (1.0.2; only the cores whose
  // hotspot runs beside the station try a network first). WiFi.status() calls both failures
  // WL_CONNECT_FAILED, so the link status is read itself.
  JoinProblem joinProblem(bool &settled) override {
    int link = cyw43_wifi_link_status(&cyw43_state, CYW43_ITF_STA);
    settled = link == CYW43_LINK_BADAUTH || link == CYW43_LINK_NONET;
    return link == CYW43_LINK_BADAUTH ? JoinProblem::WrongPassword : link == CYW43_LINK_NONET ? JoinProblem::NotFound : JoinProblem::None;
  }
#endif
  String describe() override {
    return "IP " + WiFi.localIP().toString() + ", RSSI " + String((int)WiFi.RSSI()) + " dBm";
  }
#if IOTAPS_PICO_6
  ScanDriver *scanner() override { return &scan_; }  // the scans of the setup portals' driver (1.0.2)
#endif
  bool trust(const char *pem) override {
    if (pem == nullptr || strstr(pem, "-----BEGIN CERTIFICATE-----") == nullptr) return false;
    if (!roots_.append(pem)) return false;
    tls_.setTrustAnchors(&roots_);
    tls_.setBufferSizes(1024, 1024);  // the broker accepts 1 KB TLS records
    download_.setTrustAnchors(&roots_);
    return true;
  }
  Client &secure() override { return tls_; }
  Client &secureFor(const char *host, uint16_t port) override {
    if (download_.probeMaxFragmentLength(host, port, 1024)) {
      download_.setBufferSizes(1024, 1024);
    } else {
      download_.setBufferSizes(16384, 512);
    }
    return download_;
  }
  void setTimeouts(unsigned long tcpMs, uint16_t tlsSeconds) override {
    unsigned long ms = tcpMs + (unsigned long)tlsSeconds * 1000UL;
    if (ms == 0) return;
    tls_.setTimeout(ms);
    download_.setTimeout(ms);
    plain_.setTimeout(tcpMs > 0 ? tcpMs : ms);
  }
  int tlsError(char *text, size_t size) override { return tls_.getLastSSLError(text, size); }
  Client *plain() override { return &plain_; }
  void startClock() override { NTP.begin("pool.ntp.org", "time.google.com"); }
  void addMetrics(JsonObject values) override {
    if (WiFi.status() != WL_CONNECTED) return;
    int rssi = (int)WiFi.RSSI();
    values["wifi_rssi_dbm"] = rssi;
    values["wifi_signal_pct"] = rssi <= -100 ? 0 : rssi >= -50 ? 100 : (rssi + 100) * 2;
  }
  String ip() override { return WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String(); }
  void addDetails(JsonObject attributes, bool identifying) override {
    (void)identifying;
    if (WiFi.status() == WL_CONNECTED && lastReason_[0] != '\0') attributes["wifi_disconnect_reason"] = lastReason_;
  }

 private:
  static const char *statusName(int status) {
    switch (status) {
      case WL_NO_SSID_AVAIL: return "no_ap_found";
      case WL_CONNECT_FAILED: return "connect_failed";
      case WL_CONNECTION_LOST: return "connection_lost";
      case WL_DISCONNECTED: return "disconnected";
      case WL_IDLE_STATUS: return "idle";
      default: return "down";
    }
  }
  String ssid_, password_;
#if IOTAPS_PICO_6
  WifiScanDriver scan_;
#endif
  bool started_ = false, wasUp_ = false;
  unsigned long startedAt_ = 0;
  const char *lastReason_ = "";
  BearSSL::X509List roots_;
  WiFiClientSecure tls_;
  WiFiClientSecure download_;
  WiFiClient plain_;
};
#endif

}  // namespace

Platform &platform() {
  static PicoPlatform board;
  return board;
}

#if defined(PICO_CYW43_SUPPORTED) || defined(ARDUINO_RASPBERRY_PI_PICO_W) || defined(ARDUINO_RASPBERRY_PI_PICO_2W)
Network *defaultNetwork() {
  static PicoWifi wifi;
  return &wifi;
}
#endif

}  // namespace iotaps
#endif
