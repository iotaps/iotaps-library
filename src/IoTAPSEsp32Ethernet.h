// IoTAPS over the ESP32's own Ethernet (LAN8720, IP101, RTL8201... on WT32-ETH01, Olimex
// ESP32-POE, LilyGO T-ETH; or an SPI W5500 driven by the core), with the core's TLS. Updates
// over the air and USB setup work as on Wi-Fi. Arduino core for ESP32 3.x.
//
//   #include <IoTAPS.h>
//   #include <IoTAPSEsp32Ethernet.h>
//
//   IoTAPSEsp32Ethernet ethernet;
//
//   void setup() {
//     ETH.begin();   // with your board's PHY settings: ETH.begin(ETH_PHY_LAN8720, 1, 23, 18, 16, ETH_CLOCK_GPIO0_IN)
//     IoTAPSConfig config; ...
//     IoTAPS.begin(ethernet, config);
//   }
#pragma once
#if !defined(ESP32)
#error "IoTAPSEsp32Ethernet.h is for the ESP32's own Ethernet; other boards use IoTAPSEthernet.h"
#endif

#include <ETH.h>
#include <WiFiClient.h>

#include "IoTAPS.h"
#include "iotaps/platform/EspTls.h"

class IoTAPSEsp32Ethernet : public iotaps::Network {
 public:
  const char *kind() const override { return "ethernet"; }
  void begin() override {}
  bool step(unsigned long) override { return ETH.linkUp() && ETH.localIP()[0] != 0; }
  void reset() override { tls_.broker().stop(); }
  String describe() override { return "IP " + ETH.localIP().toString() + (ETH.fullDuplex() ? ", full duplex" : ""); }
  void trustMode(uint8_t mode) override { tls_.mode(mode); }
  bool trust(const char *pem) override { return tls_.trust(pem); }
  const char *trustKind() override { return tls_.kind(); }
  bool trustUpdates() override { return iotaps::EspTls::takesBundles; }
  Client &secure() override { return tls_.broker(); }
  Client &secureFor(const char *host, uint16_t port) override { return tls_.download(host, port); }
  void setTimeouts(unsigned long tcpMs, uint16_t tlsSeconds) override { tls_.setTimeouts(tcpMs, tlsSeconds); }
  int tlsError(char *text, size_t size) override { return tls_.error(text, size); }
  Client *plain() override { return &plain_; }
  void startClock() override { configTime(0, 0, "pool.ntp.org", "time.google.com"); }
  void addMetrics(JsonObject values) override { values["eth_link_up"] = ETH.linkUp(); }

 private:
  iotaps::EspTls tls_;
  WiFiClient plain_;
};
