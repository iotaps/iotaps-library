// A minimal SNTP client (RFC 4330) over any Arduino UDP class, for networks without a clock
// of their own (Ethernet shields, some Wi-Fi modules). Never waits: send() asks, poll()
// reads the answer when it has arrived.
#pragma once

#include <Arduino.h>
#include <Udp.h>
#include <time.h>

namespace iotaps {

class Sntp {
 public:
  // Not named PORT: on SAMD that word is the CMSIS port peripheral.
  static const uint16_t NTP_PORT = 123;
  static const unsigned long RETRY_MS = 4000;
  static const uint32_t NTP_TO_UNIX = 2208988800UL;  // seconds from 1900 to 1970

  explicit Sntp(UDP &udp) : udp_(udp) {}
  void start() {
    started_ = true;
    sentAt_ = 0;
    open_ = udp_.begin(localPort_) != 0;
  }
  // The time once a server answered; 0 before.
  time_t poll() {
    if (!started_ || synced_ != 0 || !open_) return synced_ != 0 ? current() : 0;
    if (udp_.parsePacket() >= 48) {
      uint8_t packet[48];
      udp_.read(packet, sizeof(packet));
      uint32_t seconds = ((uint32_t)packet[40] << 24) | ((uint32_t)packet[41] << 16) | ((uint32_t)packet[42] << 8) |
                         packet[43];
      if (seconds > NTP_TO_UNIX) {
        synced_ = (time_t)(seconds - NTP_TO_UNIX);
        syncedAt_ = millis();
        udp_.stop();
        return current();
      }
    }
    if (sentAt_ == 0 || millis() - sentAt_ >= RETRY_MS) send();
    return 0;
  }

 private:
  time_t current() const { return synced_ + (time_t)((millis() - syncedAt_) / 1000); }
  void send() {
    static const char *const SERVERS[] = {"pool.ntp.org", "time.google.com", "time.cloudflare.com"};
    uint8_t packet[48] = {0};
    packet[0] = 0x23;  // no leap warning, version 4, client mode
    if (udp_.beginPacket(SERVERS[server_ % 3], NTP_PORT)) {
      udp_.write(packet, sizeof(packet));
      udp_.endPacket();
    }
    server_++;
    sentAt_ = millis() | 1;
  }

  UDP &udp_;
  uint16_t localPort_ = 49123;
  bool started_ = false, open_ = false;
  unsigned long sentAt_ = 0, syncedAt_ = 0;
  time_t synced_ = 0;
  uint8_t server_ = 0;
};

}  // namespace iotaps
