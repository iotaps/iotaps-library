// Wi-Fi setup without code: the board opens the hotspot "IoTAPS-<device ID>" and serves
// one small page at http://192.168.4.1 where a phone picks the network and types the password
// and the setup code (on Serial, and on the device's Connect tab). The board joins the network
// before it keeps it, and the page says how that went (1.0.2). Plain HTTP on the board's own
// hotspot; every step is short, so loop() keeps running. ESP32, ESP8266 and Pico W.
//
// The HTTP is PortalServer (PortalHttp.h, host-tested): up to three phones or tabs at a time,
// each request read as it arrives and each response written as its connection takes it (1.0.2).
// Here it meets the hotspot's WiFiServer. The hotspot is WPA2 with the password the Connect tab
// shows, and its DNS answers every name with the board, so a phone opens the page by itself.
// The page lists the networks nearby from the scans NetworkScan runs (WifiScan.h).
#pragma once

#if defined(ESP8266)
#include <ESP8266WiFi.h>
#include <WiFiUdp.h>
#elif defined(ESP32)
#include <WiFi.h>
#include <lwip/sockets.h>
#else
#include <WiFi.h>
#include <WiFiUdp.h>
#endif

#include "../PortalHttp.h"
#include "../Ports.h"
#include "WifiScan.h"

namespace iotaps {

// The hotspot beside the station (AP+STA), so the board keeps trying its own Wi-Fi while setup is
// open (1.0.2): ESP32, ESP8266, and the Pico W from arduino-pico 6 (a second CYW43 interface for
// the hotspot). Older Pico cores run the hotspot alone and the board alternates as before.
#if !defined(ARDUINO_ARCH_RP2040) || (defined(ARDUINO_PICO_MAJOR) && ARDUINO_PICO_MAJOR >= 6)
#define IOTAPS_HOTSPOT_BESIDE_STATION 1
#else
#define IOTAPS_HOTSPOT_BESIDE_STATION 0
#endif

class SoftApPortal : public SetupPortal, PortalLinks, ScanUser {
 public:
  static const size_t CHUNK = 1460;  // at most this much of a response per connection a step

  bool begin(const SetupInfo &info) override {
#if IOTAPS_HOTSPOT_BESIDE_STATION
    WiFi.mode(WIFI_AP_STA);
#else
    WiFi.mode(WIFI_AP);
#endif
    if (!WiFi.softAP(info.hotspot, info.password[0] != '\0' ? info.password : nullptr)) return false;
    IPAddress address = WiFi.softAPIP();
    if (!http_.begin(*this, address.toString().c_str(), info)) {
      WiFi.softAPdisconnect(true);
      return false;
    }
    for (uint8_t i = 0; i < 4; i++) ip_[i] = address[i];
    server_.begin();
    beginDns();
#if IOTAPS_HOTSPOT_BESIDE_STATION
    saved_ = info.saved;
    setupScan().scan.join(this);
    setupScan().scan.want();  // the networks nearby, for the page's list
#else
    http_.listsNetworks(false);  // the hotspot has the radio: no scans beside it on these cores
#endif
    return true;
  }
  // The station runs beside the hotspot, so a network from the page is joined before it is kept
  // (1.0.2); a hotspot that has the radio to itself saves it untried.
  bool keepsStation() override { return IOTAPS_HOTSPOT_BESIDE_STATION; }
  // A phone on the hotspot has the radio to itself until it leaves: the station's tries, each a
  // scan of every channel, would keep taking it away (the list's scan is one, when asked).
  bool stationRetries() override { return IOTAPS_HOTSPOT_BESIDE_STATION && WiFi.softAPgetStationNum() == 0; }

  bool poll(String &ssid, String &password, String &code) override {
    serve();
    scanStep();  // here, not in serve(): no scan starts while the board tries a network
    return http_.take(ssid, password, code);  // answer() replies
  }
  void serve() override {
    answerDns();
    http_.serve();
  }
  void answer(const SetupAnswer &answer) override { http_.answer(answer); }

  void end() override {
    if (!http_.on()) return;
    http_.end(300);  // the last pages get a moment to leave before the hotspot goes
    endDns();
#if IOTAPS_HOTSPOT_BESIDE_STATION
    setupScan().leave(this);
#endif
    server_.stop();
    WiFi.softAPdisconnect(true);
#if IOTAPS_HOTSPOT_BESIDE_STATION
    WiFi.mode(WIFI_STA);
#endif
  }

 private:
  bool accept(uint8_t slot) override {
#if (defined(ESP32) && defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3) || \
    (defined(ESP8266) && defined(ARDUINO_ESP8266_MAJOR) && ARDUINO_ESP8266_MAJOR >= 3) ||      \
    (defined(ARDUINO_PICO_MAJOR) && ARDUINO_PICO_MAJOR >= 3)
    clients_[slot] = server_.accept();
#else
    clients_[slot] = server_.available();  // older cores: the same, under its old name
#endif
    return (bool)clients_[slot];
  }
  int available(uint8_t slot) override { return clients_[slot].available(); }
  int read(uint8_t slot, char *data, size_t size) override { return clients_[slot].read((uint8_t *)data, size); }
  size_t room(uint8_t slot) override {
#if defined(ESP32)
    // The ESP32's client has no availableForWrite(): ask its socket.
    int fd = clients_[slot].fd();
    if (fd < 0) return 0;
    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(fd, &writable);
    struct timeval none = {0, 0};
    return select(fd + 1, nullptr, &writable, nullptr, &none) > 0 ? CHUNK : 0;
#else
    int space = clients_[slot].availableForWrite();
    return space <= 0 ? 0 : (size_t)space < CHUNK ? (size_t)space : CHUNK;
#endif
  }
  Print &out(uint8_t slot) override { return clients_[slot]; }
  bool connected(uint8_t slot) override { return clients_[slot].connected(); }
  void close(uint8_t slot) override { clients_[slot].stop(); }

  // The DNS: a few queries a step, only from phones on the hotspot (its /24), so the board's own
  // network beside it gets no answers from here. The ESP32 reads a plain lwIP socket (its UDP class
  // brings 2 KB more of flash); the others their WiFiUDP, each packet read whole (the ESP8266's
  // flush() would send instead).
  bool fromHotspot(const uint8_t from[4]) const { return from[0] == ip_[0] && from[1] == ip_[1] && from[2] == ip_[2]; }
#if defined(ESP32)
  void beginDns() {
    dns_ = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (dns_ < 0) return;
    struct sockaddr_in any = {};
    any.sin_family = AF_INET;
    any.sin_port = htons(53);
    any.sin_addr.s_addr = htonl(INADDR_ANY);
    if (lwip_bind(dns_, (struct sockaddr *)&any, sizeof(any)) != 0) endDns();
  }
  void endDns() {
    if (dns_ >= 0) lwip_close(dns_);  // lwIP's by name: close() here is the connections'
    dns_ = -1;
  }
  void answerDns() {
    if (dns_ < 0) return;
    uint8_t packet[PORTAL_DNS_MAX + 16];
    for (uint8_t i = 0; i < 4; i++) {
      struct sockaddr_in from = {};
      socklen_t size = sizeof(from);
      int got = lwip_recvfrom(dns_, packet, PORTAL_DNS_MAX + 1, MSG_DONTWAIT, (struct sockaddr *)&from, &size);
      if (got <= 0) return;
      uint8_t sender[4];
      memcpy(sender, &from.sin_addr.s_addr, 4);
      if (got > (int)PORTAL_DNS_MAX || !fromHotspot(sender)) continue;
      size_t answer = portalDnsAnswer(packet, (size_t)got, sizeof(packet), ip_);
      if (answer > 0) lwip_sendto(dns_, packet, answer, 0, (struct sockaddr *)&from, size);
    }
  }
  int dns_ = -1;
#else
  void beginDns() { dns_.begin(53); }
  void endDns() { dns_.stop(); }
  void answerDns() {
    uint8_t packet[PORTAL_DNS_MAX + 16];
    for (uint8_t i = 0; i < 4; i++) {
      int length = dns_.parsePacket();
      if (length <= 0) return;
      int got = dns_.read(packet, sizeof(packet));
      while (dns_.available() > 0) dns_.read();  // more than a DNS query over UDP may be
      IPAddress from = dns_.remoteIP();
      uint8_t sender[4] = {from[0], from[1], from[2], from[3]};
      if (length > (int)PORTAL_DNS_MAX || got <= 0 || !fromHotspot(sender)) continue;
      size_t answer = portalDnsAnswer(packet, (size_t)got, sizeof(packet), ip_);
      if (answer == 0) continue;
      dns_.beginPacket(from, dns_.remotePort());
      dns_.write(packet, answer);
      dns_.endPacket();
    }
  }
  WiFiUDP dns_;
#endif

  // The networks nearby (1.0.2): scanned when the hotspot opens, on Rescan and when a page finds
  // its list old (PortalServer), beside everything else; the list goes to /scan.json.
  void scanStep() {
#if IOTAPS_HOTSPOT_BESIDE_STATION
    SetupScan &shared = setupScan();
    if (http_.wantsScan()) shared.scan.want();
    shared.step();
    http_.scanning(shared.scan.busy());
#endif
  }
  void scanned(ScanSource &found) override {
    scanListJson(found, saved_.c_str(), SCAN_PAGE_LIMIT, http_.networks());
    http_.listed();
  }

  WiFiServer server_{80};
  WiFiClient clients_[PortalServer::SLOTS];
  String saved_;  // the network the board keeps, marked in the list
  uint8_t ip_[4] = {192, 168, 4, 1};
  PortalServer http_;
};

}  // namespace iotaps
