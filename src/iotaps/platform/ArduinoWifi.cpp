// Arduino boards with Wi-Fi modules:
// - WiFiNINA (MKR WiFi 1010, Nano 33 IoT, Nano RP2040 Connect): TLS runs on the board with
//   "SSLClient" against the connection's root certificate, so nothing has to be uploaded to the
//   NINA module.
// - UNO R4 WiFi (WiFiS3): TLS in the ESP32-S3 module, given the root certificate.
// - Portenta H7, GIGA R1 WiFi, Nicla Vision, Opta WiFi (mbed WiFi): Mbed TLS, given the root
//   certificate.
// The clock comes from the module (WiFi.getTime()). There is no storage for a connection
// saved over USB: the connection is compiled in (IoTAPSConfig). Updates over the air: the
// Portenta H7, GIGA R1 and Opta with the MCUboot bootloader (<IoTAPSMcuboot.h>), the UNO R4 WiFi
// through its module (<IoTAPSUnoR4Ota.h>), the MKR WiFi 1010 and Nano 33 IoT through the core's SNU
// loader (<IoTAPSSamdOta.h>), the Nano RP2040 Connect through its SFU loader
// (<IoTAPSNanoRp2040Ota.h>); a sketch without one of them, and the Nicla Vision, say "no-ota".
// System telemetry: the CPU clock, free memory (SAMD, RA4M1; mbed with heap statistics),
// the flash size, why the board started (SAMD, mbed) and the IP address; nothing they cannot
// measure.
#define IOTAPS_LIBRARY_SOURCE  // IoTAPS.h: this is the library, not a sketch
#if defined(ARDUINO_SAMD_MKRWIFI1010) || defined(ARDUINO_SAMD_NANO_33_IOT) || defined(ARDUINO_UNOR4_WIFI) || \
    defined(ARDUINO_PORTENTA_H7_M7) || defined(ARDUINO_GIGA) || defined(ARDUINO_NICLA_VISION) ||           \
    defined(ARDUINO_OPTA) || defined(ARDUINO_NANO_RP2040_CONNECT)

#if defined(ARDUINO_ARCH_MBED)
#define IOTAPS_MBED_OS 1  // Mbed OS threads: the network gets one of its own
#endif

#if defined(ARDUINO_SAMD_MKRWIFI1010) || defined(ARDUINO_SAMD_NANO_33_IOT) || defined(ARDUINO_NANO_RP2040_CONNECT)
#define IOTAPS_WIFININA 1
#include <SSLClient.h>
#include <WiFiNINA.h>

#include "PemTrust.h"
#elif defined(ARDUINO_UNOR4_WIFI)
#define IOTAPS_WIFIS3 1
#include <WiFiS3.h>
#include <WiFiSSLClient.h>
#else
#define IOTAPS_MBED_WIFI 1
#include <WiFi.h>
#include <WiFiSSLClient.h>
#endif

#include "../../IoTAPS.h"
#if IOTAPS_MBED_OS
#include <mbed.h>
#include <rtos.h>
#endif
#if defined(ARDUINO_ARCH_SAMD) || defined(ARDUINO_UNOR4_WIFI)
extern "C" char *sbrk(int incr);
#endif

namespace iotaps {
namespace {

class ArduinoPlatform : public Platform {
 public:
  const char *chip() override {
#if defined(ARDUINO_ARCH_SAMD)
    return "samd21";
#elif defined(ARDUINO_UNOR4_WIFI)
    return "ra4m1";
#elif defined(ARDUINO_NANO_RP2040_CONNECT)
    return "rp2040";
#else
    return "stm32h7";
#endif
  }
  uint32_t random32() override {
    // Analog noise and the clock: enough for a boot id (TLS seeds its own generator).
    uint32_t value = micros();
    for (int i = 0; i < 32; i++) value = (value << 1) ^ (uint32_t)analogRead(A0) ^ (value >> 31);
    return value ^ millis();
  }
  void restart() override { NVIC_SystemReset(); }
  // Updates over the air when the sketch opts in: <IoTAPSMcuboot.h> on the Portenta H7,
  // GIGA and Opta, <IoTAPSUnoR4Ota.h> on the UNO R4 WiFi, <IoTAPSSamdOta.h> on the MKR WiFi 1010
  // and Nano 33 IoT, <IoTAPSNanoRp2040Ota.h> on the Nano RP2040 Connect. Nothing on the Nicla
  // Vision (its core has no loader that installs an image).
  Updater *updater() override { return boardUpdater(); }
  long cpuMhz() override {
#if defined(ARDUINO_NANO_RP2040_CONNECT)
    return 133;
#else
    return (long)(SystemCoreClock / 1000000UL);
#endif
  }
  long freeHeap() override {
#if defined(ARDUINO_ARCH_SAMD) || defined(ARDUINO_UNOR4_WIFI)
    // Between the top of the heap and the stack: what malloc() can still take.
    char top;
    return (long)(&top - sbrk(0));
#elif IOTAPS_MBED_OS && defined(MBED_HEAP_STATS_ENABLED) && MBED_HEAP_STATS_ENABLED
    mbed_stats_heap_t heap;
    mbed_stats_heap_get(&heap);
    return (long)(heap.reserved_size - heap.current_size);
#else
    return -1;
#endif
  }
  long flashSize() override {
#if defined(ARDUINO_ARCH_SAMD)
    return (long)NVMCTRL->PARAM.bit.NVMP * (8L << NVMCTRL->PARAM.bit.PSZ);
#elif defined(ARDUINO_UNOR4_WIFI)
    return 256L * 1024L;
#elif defined(ARDUINO_NANO_RP2040_CONNECT)
    return 16L * 1024L * 1024L;  // the QSPI flash beside the chip
#else
    return 2L * 1024L * 1024L;  // STM32H747
#endif
  }
  String resetReason() override {
#if defined(ARDUINO_ARCH_SAMD)
    uint8_t cause = PM->RCAUSE.reg;
    if (cause & PM_RCAUSE_POR) return "Power on";
    if (cause & (PM_RCAUSE_BOD12 | PM_RCAUSE_BOD33)) return "Brownout";
    if (cause & PM_RCAUSE_WDT) return "Watchdog";
    if (cause & PM_RCAUSE_SYST) return "Software restart";
    if (cause & PM_RCAUSE_EXT) return "Reset pin";
    return "Unknown";
#elif IOTAPS_MBED_OS && defined(DEVICE_RESET_REASON)
    switch (mbed::ResetReason::get()) {
      case RESET_REASON_POWER_ON: return "Power on";
      case RESET_REASON_PIN_RESET: return "Reset pin";
      case RESET_REASON_BROWN_OUT: return "Brownout";
      case RESET_REASON_SOFTWARE: return "Software restart";
      case RESET_REASON_WATCHDOG: return "Watchdog";
      case RESET_REASON_LOCKUP: return "Lockup";
      default: return "Unknown";
    }
#else
    return "Unknown";
#endif
  }
#if IOTAPS_MBED_OS
  // Mbed OS threads: the network gets one of its own beside loop().
  bool startTask(void (*body)(void *), void *arg) override {
    thread_ = new rtos::Thread(osPriorityNormal, 16 * 1024, nullptr, "iotaps-net");
    return thread_->start(mbed::callback(body, arg)) == osOK;
  }
  void lock() override { mutex_.lock(); }
  void unlock() override { mutex_.unlock(); }

 private:
  rtos::Thread *thread_ = nullptr;
  rtos::Mutex mutex_;  // recursive
#endif
};

int signalPercent(int rssi) { return rssi <= -100 ? 0 : rssi >= -50 ? 100 : (rssi + 100) * 2; }

class ModuleWifi : public Network {
 public:
  static const unsigned long RETRY_MS = 30000;
  const char *kind() const override { return "wifi"; }
  bool needsSsid() const override { return true; }
  void configure(const char *ssid, const char *password) override {
    ssid_ = ssid;
    password_ = password;
  }
  // A network given again (several Wi-Fi networks, 1.0.2) is joined at the next step.
  void begin() override { started_ = false; }
  bool step(unsigned long now) override {
    if (WiFi.status() == WL_CONNECTED) return true;
    if (started_ && now - startedAt_ < RETRY_MS) return false;
    // Joining a network blocks for a few seconds on these modules (no asynchronous join).
    WiFi.disconnect();
    WiFi.begin(ssid_.c_str(), password_.c_str());
    started_ = true;
    startedAt_ = now;
    return WiFi.status() == WL_CONNECTED;
  }
  void reset() override {
    secure().stop();
    WiFi.disconnect();
    started_ = false;
  }
  bool linkUp() override { return WiFi.status() == WL_CONNECTED; }
  String describe() override {
    IPAddress ip = WiFi.localIP();
    char text[48];
    snprintf(text, sizeof(text), "IP %u.%u.%u.%u, RSSI %d dBm", ip[0], ip[1], ip[2], ip[3], (int)WiFi.RSSI());
    return String(text);
  }
  bool trust(const char *pem) override {
    if (pem == nullptr || strstr(pem, "-----BEGIN CERTIFICATE-----") == nullptr) return false;
#if IOTAPS_WIFININA
    return tls_.trust(underTls_, pem);
#else
    tls_.setCACert(pem);
    return true;
#endif
  }
  Client &secure() override {
#if IOTAPS_WIFININA
    return tls_.client();
#else
    return tls_;
#endif
  }
  void setTimeouts(unsigned long tcpMs, uint16_t tlsSeconds) override {
    unsigned long tls = tcpMs + (unsigned long)tlsSeconds * 1000UL;
#if IOTAPS_WIFININA
    if (tcpMs > 0) {
      underTls_.setConnectionTimeout((uint16_t)(tcpMs > 65000 ? 65000 : tcpMs));
      plain_.setConnectionTimeout((uint16_t)(tcpMs > 65000 ? 65000 : tcpMs));
    }
    if (tls > 0) tls_.setTimeout(tls);
#elif IOTAPS_WIFIS3
    if (tls > 0) tls_.setConnectionTimeout((int)tls);
    if (tcpMs > 0) plain_.setConnectionTimeout((int)tcpMs);
#else
    if (tls > 0) tls_.setSocketTimeout(tls);
    if (tcpMs > 0) plain_.setSocketTimeout(tcpMs);
#endif
  }
  int tlsError(char *text, size_t size) override {
#if IOTAPS_WIFININA
    return tls_.error(text, size);
#else
    (void)text, (void)size;
    return 0;
#endif
  }
  Client *plain() override { return &plain_; }
  time_t syncedTime() override {
    if (millis() - askedAt_ < 2000 && askedAt_ != 0) return 0;
    askedAt_ = millis() | 1;
    unsigned long epoch = WiFi.getTime();
    return epoch > 1700000000UL ? (time_t)epoch : 0;
  }
  void addMetrics(JsonObject values) override {
    if (WiFi.status() != WL_CONNECTED) return;
    int rssi = (int)WiFi.RSSI();
    values["wifi_rssi_dbm"] = rssi;
    values["wifi_signal_pct"] = signalPercent(rssi);
  }
  String ip() override {
    if (WiFi.status() != WL_CONNECTED) return String();
    IPAddress ip = WiFi.localIP();
    char text[16];
    snprintf(text, sizeof(text), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    return String(text);
  }
  // The modules give no channel; the network's name only when the sketch allows identifying data.
  void addDetails(JsonObject attributes, bool identifying) override {
    if (identifying && WiFi.status() == WL_CONNECTED) attributes["wifi_ssid"] = String(WiFi.SSID());
  }

 private:
  String ssid_, password_;
  bool started_ = false;
  unsigned long startedAt_ = 0, askedAt_ = 0;
  WiFiClient plain_;
#if IOTAPS_WIFININA
  WiFiClient underTls_;
  BearTls tls_{A0};
#else
  WiFiSSLClient tls_;
#endif
};

}  // namespace

Platform &platform() {
  static ArduinoPlatform board;
  return board;
}

Network *defaultNetwork() {
  static ModuleWifi wifi;
  return &wifi;
}

}  // namespace iotaps
#endif
