// IoTAPS over the Ethernet of the Mbed OS boards: Portenta H7 (with a Vision Shield or the
// Breakout), Opta, Portenta Machine Control. TLS by Mbed TLS against the connection's root
// certificate; the clock from NTP. Arduino Mbed OS Portenta or Opta core.
//
//   #include <IoTAPS.h>
//   #include <IoTAPSMbedEthernet.h>
//
//   IoTAPSMbedEthernet ethernet;
//
//   void setup() {
//     IoTAPS.begin(ethernet, DEVICE_ID, DEVICE_SECRET);
//     // or with Wi-Fi first: IoTAPS.addNetwork(IoTAPS.wifi()).addNetwork(ethernet);
//   }
//   void loop() { IoTAPS.run(); }
//
// The address comes from DHCP; ethernet.setStaticIp(ip, dns, gateway, subnet) sets one instead.
// The network runs in its own Mbed OS thread, so a DHCP wait never holds up loop().
#pragma once
#if !defined(ARDUINO_ARCH_MBED)
#error "IoTAPSMbedEthernet.h is for the Mbed OS boards (Portenta H7, Opta); other boards use IoTAPSEthernet.h"
#endif
#include <EthernetSSLClient.h>
#include <PortentaEthernet.h>
#include "IoTAPS.h"

class IoTAPSMbedEthernet : public iotaps::Network {
 public:
  static const unsigned long RETRY_MS = 30000;
  static const unsigned long DHCP_TIMEOUT_MS = 10000;
  void setStaticIp(IPAddress ip, IPAddress dns, IPAddress gateway, IPAddress subnet) {
    ip_ = ip, dns_ = dns, gateway_ = gateway, subnet_ = subnet;
    static_ = true;
  }
  const char *kind() const override { return "ethernet"; }
  void begin() override {}
  bool step(unsigned long now) override {
    if (up_) {
      if (Ethernet.linkStatus() == LinkOFF) up_ = false;
      return up_;
    }
    if (tried_ && now - triedAt_ < RETRY_MS) return false;
    tried_ = true;
    triedAt_ = now;
    if (static_) {
      up_ = Ethernet.begin(nullptr, ip_, dns_, gateway_, subnet_, DHCP_TIMEOUT_MS, 4000) != 0;
    } else {
      up_ = Ethernet.begin(nullptr, DHCP_TIMEOUT_MS, 4000) != 0;
    }
    return up_ && Ethernet.linkStatus() != LinkOFF;
  }
  void reset() override {
    tls_.stop();
    Ethernet.disconnect();
    up_ = false;
    tried_ = false;
  }
  String describe() override { return "IP " + ip(); }
  bool trust(const char *pem) override {
    if (pem == nullptr || strstr(pem, "-----BEGIN CERTIFICATE-----") == nullptr) return false;
    tls_.setCACert(pem);
    return true;
  }
  Client &secure() override { return tls_; }
  void setTimeouts(unsigned long tcpMs, uint16_t tlsSeconds) override {
    unsigned long tls = tcpMs + (unsigned long)tlsSeconds * 1000UL;
    if (tls > 0) tls_.setSocketTimeout(tls);
    if (tcpMs > 0) plain_.setSocketTimeout(tcpMs);
  }
  Client *plain() override { return &plain_; }
  time_t syncedTime() override {
    if (askedAt_ != 0 && millis() - askedAt_ < 5000) return 0;
    askedAt_ = millis() | 1;
    unsigned long epoch = Ethernet.getTime();
    return epoch > 1700000000UL ? (time_t)epoch : 0;
  }
  void addMetrics(JsonObject values) override { values["eth_link_up"] = Ethernet.linkStatus() != LinkOFF; }
  String ip() override {
    IPAddress ip = Ethernet.localIP();
    char text[16];
    snprintf(text, sizeof(text), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    return String(text);
  }

 private:
  bool static_ = false, up_ = false, tried_ = false;
  IPAddress ip_, dns_, gateway_, subnet_;
  unsigned long triedAt_ = 0, askedAt_ = 0;
  EthernetSSLClient tls_;
  EthernetClient plain_;
};
