// Raspberry Pi Pico W / Pico 2 W (the arduino-pico core): the board (LittleFS, updates over
// the air through the core's Updater, restart, memory) and the CYW43 Wi-Fi with BearSSL.
// Choose a flash layout with a file system (Tools > Flash Size, e.g. "2MB (Sketch: 1MB, FS:
// 1MB)"): the connection, and an update while it downloads, are kept there.
#define IOTAPS_LIBRARY_SOURCE  // IoTAPS.h: this is the library, not a sketch
#if defined(ARDUINO_ARCH_RP2040) && !defined(ARDUINO_ARCH_MBED)
#include <Updater.h>
#include <WiFi.h>
#include <time.h>

#include "../../IoTAPS.h"
#include "LittleFsStore.h"
#if defined(__FREERTOS)
#include <FreeRTOS.h>
#include <semphr.h>
#include <task.h>
#endif

extern uint8_t _FS_start;
extern uint8_t _FS_end;

namespace iotaps {
namespace {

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
  long cpuMhz() override { return (long)(rp2040.f_cpu() / 1000000UL); }
  float chipTempC() override { return analogReadTemp(); }
#if defined(PICO_FLASH_SIZE_BYTES)
  long flashSize() override { return (long)PICO_FLASH_SIZE_BYTES; }
#endif
  uint32_t random32() override { return rp2040.hwrand32(); }
  void restart() override { rp2040.reboot(); }
  Stream *console() override { return &Serial; }
  Store *store() override { return &store_; }
  SetupPortal *setupPortal() override { return wifiSetupPortal(); }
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
  void lock() override {
    if (mutex_ != nullptr) xSemaphoreTakeRecursive(mutex_, portMAX_DELAY);
  }
  void unlock() override {
    if (mutex_ != nullptr) xSemaphoreGiveRecursive(mutex_);
  }
#endif

 private:
#if defined(__FREERTOS)
  SemaphoreHandle_t mutex_ = nullptr;
#endif
  bool hasFileSystem() { return (size_t)(&_FS_end - &_FS_start) > 8192; }
  LittleFsStore store_;
  PicoUpdater updater_;
};

#if defined(PICO_CYW43_SUPPORTED) || defined(ARDUINO_RASPBERRY_PI_PICO_W) || defined(ARDUINO_RASPBERRY_PI_PICO_2W)
class PicoWifi : public Network {
 public:
  static const unsigned long RETRY_MS = 30000;
  const char *kind() const override { return "wifi"; }
  bool needsSsid() const override { return true; }
  void configure(const char *ssid, const char *password) override {
    ssid_ = ssid;
    password_ = password;
  }
  void begin() override { WiFi.mode(WIFI_STA); }
  bool step(unsigned long now) override {
    if (WiFi.status() == WL_CONNECTED) return true;
    if (!started_ || now - startedAt_ >= RETRY_MS) {
      if (started_) WiFi.disconnect();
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
  }
  String describe() override {
    return "IP " + WiFi.localIP().toString() + ", RSSI " + String((int)WiFi.RSSI()) + " dBm";
  }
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

 private:
  String ssid_, password_;
  bool started_ = false;
  unsigned long startedAt_ = 0;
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
