// IoTAPS over a WIZnet Ethernet chip (W5100, W5200, W5500: Ethernet Shield, Ethernet
// FeatherWing, W5500 modules) with the "Ethernet" library, TLS by "SSLClient" (BearSSL).
// Works on boards with 32 KB of RAM or more (UNO R4, MKR, Zero, Due, Teensy, ESP32, RP2040,
// STM32...). Classic AVR boards (Uno, Mega) have too little RAM for TLS: see IoTAPSLink.h.
//
//   #include <IoTAPS.h>
//   #include <IoTAPSEthernet.h>
//
//   byte mac[] = {0x02, 0x10, 0x20, 0x30, 0x40, 0x50};   // a locally administered address
//   IoTAPSEthernet ethernet(mac, 10);                    // the chip's CS pin
//
//   void setup() {
//     IoTAPSConfig config; ...
//     IoTAPS.begin(ethernet, config);
//   }
//   void loop() { IoTAPS.run(); }
//
// The address comes from DHCP; ethernet.setStaticIp(ip, dns, gateway, subnet) sets one
// instead. The clock comes from NTP over UDP (or the HTTP Date fallback). Every envelope
// carries eth_link_up. The broker certificate is verified against config.rootCa.
//
// Libraries besides IoTAPS, MQTT and ArduinoJson: "Ethernet" (Arduino) and
// "SSLClient" (OPEnS Lab).
#pragma once

#include <Ethernet.h>
#include <EthernetUdp.h>
#include <SPI.h>

#include "IoTAPS.h"
#include "iotaps/platform/PemTrust.h"
#include "iotaps/platform/Sntp.h"

class IoTAPSEthernet : public iotaps::Network {
 public:
  static const unsigned long RETRY_MS = 30000;
  static const unsigned long DHCP_TIMEOUT_MS = 6000;  // one DHCP attempt waits this long at most

  // `randomPin`: an unconnected analog pin, read to seed the TLS random generator.
  IoTAPSEthernet(const uint8_t mac[6], int csPin = 10, int randomPin = A0)
      : csPin_(csPin), tls_(randomPin), sntp_(udp_) {
    memcpy(mac_, mac, 6);
  }
  void setStaticIp(IPAddress ip, IPAddress dns, IPAddress gateway, IPAddress subnet) {
    ip_ = ip, dns_ = dns, gateway_ = gateway, subnet_ = subnet;
    static_ = true;
  }

  const char *kind() const override { return "ethernet"; }
  void begin() override {
    if (csPin_ >= 0) Ethernet.init(csPin_);
  }
  bool step(unsigned long now) override {
    if (up_) {
      if (Ethernet.linkStatus() == LinkOFF) {
        up_ = false;
        return false;
      }
      if (!static_) Ethernet.maintain();
      return true;
    }
    if (tried_ && now - triedAt_ < RETRY_MS) return false;
    tried_ = true;
    triedAt_ = now;
    if (Ethernet.hardwareStatus() == EthernetNoHardware && hardwareChecked_) return false;
    if (static_) {
      Ethernet.begin(mac_, ip_, dns_, gateway_, subnet_);
      up_ = Ethernet.linkStatus() != LinkOFF;
    } else {
      up_ = Ethernet.begin(mac_, DHCP_TIMEOUT_MS, 2000) != 0;
    }
    if (!hardwareChecked_) {
      hardwareChecked_ = true;
      if (Ethernet.hardwareStatus() == EthernetNoHardware) {
        Serial.println("\nNo Ethernet chip answers: check the wiring and the CS pin");
        return false;
      }
    }
    return up_;
  }
  void reset() override {
    if (tls_.ready()) tls_.client().stop();
    up_ = false;
    tried_ = false;
  }
  String describe() override { return "IP " + ipText(Ethernet.localIP()); }
  bool trust(const char *pem) override { return tls_.trust(plainForTls_, pem); }
  void setTimeouts(unsigned long tcpMs, uint16_t tlsSeconds) override {
    if (tcpMs > 0) {
      plainForTls_.setConnectionTimeout((uint16_t)(tcpMs > 65000 ? 65000 : tcpMs));
      plain_.setConnectionTimeout((uint16_t)(tcpMs > 65000 ? 65000 : tcpMs));
    }
    unsigned long tls = tcpMs + (unsigned long)tlsSeconds * 1000UL;
    if (tls > 0) tls_.setTimeout(tls);
  }
  Client &secure() override { return tls_.client(); }
  int tlsError(char *text, size_t size) override { return tls_.error(text, size); }
  Client *plain() override { return &plain_; }
  void startClock() override { sntp_.start(); }
  time_t syncedTime() override { return sntp_.poll(); }
  void addMetrics(JsonObject values) override { values["eth_link_up"] = Ethernet.linkStatus() != LinkOFF; }

 private:
  static String ipText(IPAddress ip) {
    char text[16];
    snprintf(text, sizeof(text), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    return String(text);
  }

  uint8_t mac_[6];
  int csPin_;
  bool static_ = false;
  IPAddress ip_, dns_, gateway_, subnet_;
  bool up_ = false, tried_ = false, hardwareChecked_ = false;
  unsigned long triedAt_ = 0;
  EthernetClient plainForTls_;  // under TLS
  EthernetClient plain_;        // the HTTP clock
  EthernetUDP udp_;
  iotaps::BearTls tls_;
  iotaps::Sntp sntp_;
};
