// The ESP cores' TLS client, shared by Wi-Fi and Ethernet on ESP32 and ESP8266 (both go
// through the same lwIP stack). The broker certificate is always verified against the PEM.
#pragma once
#if defined(ESP32) || defined(ESP8266)

#include <WiFiClientSecure.h>
#if defined(ESP32)
#include <esp_heap_caps.h>
#endif

#include "../Ports.h"
#include "../Trust.h"
#include "LetsEncryptY.h"

namespace iotaps {

#if defined(ESP32)
// One contiguous block, taken at startup and given up only for a handshake.
// After the first session the largest free block is about 40 KB, and a new
// ESP32 handshake does not finish in that hole: it stops at mbedtls -1.
class ReservedClient : public Client {
 public:
  explicit ReservedClient(WiFiClientSecure &inner) : inner_(inner) {}

  int connect(IPAddress ip, uint16_t port) override { return open([this, ip, port]() { return inner_.connect(ip, port); }); }
  int connect(const char *host, uint16_t port) override { return open([this, host, port]() { return inner_.connect(host, port); }); }
  size_t write(uint8_t b) override { return inner_.write(b); }
  size_t write(const uint8_t *buffer, size_t size) override { return inner_.write(buffer, size); }
  int available() override { return inner_.available(); }
  int read() override { return inner_.read(); }
  int read(uint8_t *buffer, size_t size) override { return inner_.read(buffer, size); }
  int peek() override { return inner_.peek(); }
  void flush() override { inner_.flush(); }
  void stop() override {
    inner_.stop();
    hold();
  }
  uint8_t connected() override { return inner_.connected(); }
  operator bool() override { return (bool)inner_; }

  static void hold() {
    if (reserve_ != nullptr) return;
    // Internal RAM, where the handshake needs the hole: on a board with PSRAM a plain malloc of
    // this size may land in PSRAM, and freeing it would leave the internal heap as it was (1.0.2).
    reserve_ = static_cast<uint8_t *>(heap_caps_malloc(RESERVE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  }
  // The reserve lent to the Bluetooth stack while setup runs (1.0.3, BlePortal.h): no handshake
  // happens then, and without it Bluedroid ran out of memory beside the hotspot on the classic
  // ESP32 (an assert in btm_init at every start). hold() takes it back once Bluetooth stopped.
  static void lend() {
    if (reserve_ == nullptr) return;
    heap_caps_free(reserve_);
    reserve_ = nullptr;
  }

 private:
  static constexpr size_t RESERVE = 48 * 1024;

  template <typename Connect>
  int open(Connect connect) {
    // The handshake needs one contiguous block. Release the reserve right before connect()
    // so mbedTLS gets that hole; while connected, mbedTLS holds it without wasting a second
    // 48 KB block. On failure or stop(), hold() reclaims it before anything fragments it.
    if (reserve_ != nullptr) {
      heap_caps_free(reserve_);
      reserve_ = nullptr;
    }
    int ok = connect();
    if (ok > 0) {
      spent_ = true;
    } else {
      inner_.stop();
      hold();
    }
    return ok;
  }

  WiFiClientSecure &inner_;
  static uint8_t *reserve_;
  static bool spent_;
};

inline uint8_t *ReservedClient::reserve_ = nullptr;
inline bool ReservedClient::spent_ = false;
#endif

class EspTls {
 public:
#if defined(ESP32)
  EspTls() : brokerClient_(broker_), downloadClient_(download_) { ReservedClient::hold(); }
  Client &broker() {
    last_ = &broker_;
    return brokerClient_;
  }
#else
  Client &broker() { return broker_; }
#endif

  // IoTAPSConfig::tlsTrust (1.0.2), before trust().
  void mode(uint8_t trustMode) { mode_ = trustMode; }
  // What trust() made of the roots (Trust.h).
  const char *kind() const { return kind_; }
  // Only the ESP32's TLS takes a trust bundle (Ports.h Network::trustUpdates).
#if defined(ESP32)
  static constexpr bool takesBundles = true;
#else
  static constexpr bool takesBundles = false;
#endif

  bool trust(const char *pem) {
    if (pem == nullptr || strstr(pem, "-----BEGIN CERTIFICATE-----") == nullptr) return false;
#if defined(ESP32)
    if (mode_ == IOTAPS_TRUST_BUNDLE) {
      // A trust bundle IoTAPS sent (1.0.2): exactly what it holds.
      pem_ = pem;
      kind_ = TRUST_BUNDLE;
      broker_.setCACert(pem_);
      return true;
    }
    if (mode_ == IOTAPS_TRUST_ROOTS && hasIsrgRoot(pem)) {
      // Asked for (1.0.2, as measured on the ESP32): the ISRG roots as given, so the board
      // also checks the signatures on the YR intermediate and on Root YR, both made with 4096-bit
      // keys (Root YR's and ISRG Root X1's).
      pem_ = pem;
    } else {
      // The library's choice: a public Let's Encrypt bundle is replaced by the 2048-bit YR
      // intermediates alone, so the handshake does not also parse the 4096-bit roots (that failed
      // as SSL -32512 in the 2.x libraries).
      pem_ = withLetsEncryptY(pem);
    }
    kind_ = trustKindOf(pem_);
    broker_.setCACert(pem_);
#else
    if (!roots_.append(pem)) return false;
    kind_ = trustKindOf(pem);
    broker_.setTrustAnchors(&roots_);
    // The broker accepts 1 KB TLS records (max fragment length); the 16 KB default receive
    // buffer leaves too little memory for the handshake.
    broker_.setBufferSizes(1024, 1024);
#endif
    return true;
  }
  Client &download(const char *host, uint16_t port) {
#if defined(ESP32)
    (void)host, (void)port;
    download_.setCACert(pem_);
    last_ = &download_;
    return downloadClient_;
#else
    (void)host, (void)port;
    download_.setTrustAnchors(&roots_);
    // 1 KB records when the server agrees; otherwise the full 16 KB.
    if (download_.probeMaxFragmentLength(host, port, 1024)) {
      download_.setBufferSizes(1024, 1024);
    } else {
      download_.setBufferSizes(16384, 512);
    }
    return download_;
#endif
  }
  void setTimeouts(unsigned long tcpMs, uint16_t tlsSeconds) {
#if defined(ESP32)
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    if (tcpMs > 0) {
      broker_.setConnectionTimeout(tcpMs);
      download_.setConnectionTimeout(tcpMs);
    }
#endif
    if (tlsSeconds > 0) {
      broker_.setHandshakeTimeout(tlsSeconds);
      download_.setHandshakeTimeout(tlsSeconds);
    }
#else
    // BearSSL's connect and handshake both wait at most the client's timeout.
    unsigned long ms = tcpMs + (unsigned long)tlsSeconds * 1000UL;
    if (ms > 0) {
      broker_.setTimeout(ms);
      download_.setTimeout(ms);
    }
#endif
  }
  int error(char *text, size_t size) {
#if defined(ESP32)
    return (last_ != nullptr ? last_ : &broker_)->lastError(text, size);
#else
    int code = broker_.getLastSSLError(text, size);
    return code;
#endif
  }

 private:
  uint8_t mode_ = IOTAPS_TRUST_AUTO;
  const char *kind_ = nullptr;
#if defined(ESP32)
  const char *pem_ = nullptr;
  WiFiClientSecure broker_;
  ReservedClient brokerClient_;
  WiFiClientSecure download_;
  ReservedClient downloadClient_;
  WiFiClientSecure *last_ = &broker_;
#else
  BearSSL::X509List roots_;
  BearSSL::WiFiClientSecure broker_;
  BearSSL::WiFiClientSecure download_;
#endif
};

}  // namespace iotaps
#endif
