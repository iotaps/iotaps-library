// The ESP32 / ESP8266 Wi-Fi network.
#pragma once
#if defined(ESP32) || defined(ESP8266)

#if defined(ESP32)
#include <WiFi.h>
#else
#include <ESP8266WiFi.h>
#endif
#include <time.h>

#include "../WifiReason.h"
#include "EspTls.h"
#include "WifiScan.h"

namespace iotaps {

inline int wifiSignalPercent(int rssi) {
  if (rssi <= -100) return 0;
  if (rssi >= -50) return 100;
  return (rssi + 100) * 2;
}

class EspWifiNetwork : public Network {
 public:
  static const unsigned long RETRY_MS = 30000;  // start the association again after this
  // After a drop the driver reconnects by itself (setAutoReconnect): a begin() in that time cuts
  // across it, so it gets this long first (1.0.2).
  static const unsigned long DRIVER_RETRY_MS = 15000;

  const char *kind() const override { return "wifi"; }
  bool needsSsid() const override { return true; }
  void configure(const char *ssid, const char *password) override {
    ssid_ = ssid;
    password_ = password;
  }
  void begin() override {
    // No flash write on every connect, and no modem sleep: with modem sleep some access points
    // drop the board every few minutes.
    WiFi.persistent(false);
    // Called again with a new network (Wi-Fi setup): it is joined at the next step, not after
    // the retry wait of the old one (1.0.2).
    if (started_) stopStation();
    started_ = false;
    wasUp_ = dropped_ = false;
    joinProblem_ = 0;  // what the driver says about this network from now on
    joinRepeats_ = 0;
    // The setup hotspot stays up while the board tries a network sent from it (1.0.2): AP+STA.
    WiFi.mode((WiFi.getMode() & WIFI_AP) ? WIFI_AP_STA : WIFI_STA);
#if defined(ESP32)
    WiFi.setSleep(false);
#else
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
#endif
    WiFi.setAutoReconnect(true);
    applyTxPower();
    listen();
  }
#if defined(ESP32)
  // Brownout restarts in a row (1.0.2; only the ESP32 has a brownout detector): the radio sends
  // with at most this much, from the next join on (the driver drops the setting when it restarts).
  bool limitTxPower(float dBm) override {
    txQuarterDbm_ = (int)(dBm * 4);
    applyTxPower();
    return true;
  }
#endif
  bool step(unsigned long now) override {
    if (WiFi.status() == WL_CONNECTED) {
      wasUp_ = true;
      return true;
    }
    if (wasUp_) {
      // The link just went down: the driver's own reconnect first (1.0.2).
      wasUp_ = false;
      dropped_ = true;
      droppedAt_ = now;
    }
    if (dropped_) {
      if (now - droppedAt_ < DRIVER_RETRY_MS) return false;
      dropped_ = false;
      join(now);
      return false;
    }
    // WL_IDLE_STATUS and WL_DISCONNECTED are how an association still in progress
    // looks. begin() again in that window is what the driver rejects with
    // "sta is connecting, cannot set config", and the association never finishes.
    wl_status_t status = WiFi.status();
    bool inProgress = started_ && (status == WL_IDLE_STATUS || status == WL_DISCONNECTED);
    unsigned long wait = inProgress ? RETRY_MS * 2 : RETRY_MS;
    if (started_ && now - startedAt_ < wait) return false;
    join(now);
    return false;
  }
  bool linkUp() override { return WiFi.status() == WL_CONNECTED; }
  String downReason() override { return wifiReasonText(lastReason_); }
  // The driver retries by itself (setAutoReconnect): its word is final once two attempts in a row
  // said it, or once it stopped trying (an ESP32 after an authentication failure) (1.0.2).
  JoinProblem joinProblem(bool &settled) override {
    JoinProblem problem = (JoinProblem)joinProblem_;
    settled = problem != JoinProblem::None && (joinRepeats_ >= 2 || WiFi.status() == WL_CONNECT_FAILED);
    return problem;
  }
  void reset() override {
    tls_.broker().stop();
    stopStation();
    started_ = false;
    wasUp_ = dropped_ = false;  // left on purpose: the next step joins at once
  }
  String describe() override {
    return "IP " + WiFi.localIP().toString() + ", RSSI " + String((int)WiFi.RSSI()) + " dBm";
  }
  ScanDriver *scanner() override { return &scan_; }  // the scans of the setup portals' driver (1.0.2)
  void trustMode(uint8_t mode) override { tls_.mode(mode); }
  bool trust(const char *pem) override { return tls_.trust(pem); }
  const char *trustKind() override { return tls_.kind(); }
  bool trustUpdates() override { return EspTls::takesBundles; }
  Client &secure() override { return tls_.broker(); }
  Client &secureFor(const char *host, uint16_t port) override { return tls_.download(host, port); }
  void setTimeouts(unsigned long tcpMs, uint16_t tlsSeconds) override { tls_.setTimeouts(tcpMs, tlsSeconds); }
  int tlsError(char *text, size_t size) override { return tls_.error(text, size); }
  Client *plain() override { return &plain_; }
  void startClock() override { configTime(0, 0, "pool.ntp.org", "time.google.com"); }
  void addMetrics(JsonObject values) override {
    if (WiFi.status() != WL_CONNECTED) return;
    int rssi = (int)WiFi.RSSI();
    values["wifi_rssi_dbm"] = rssi;
    values["wifi_signal_pct"] = wifiSignalPercent(rssi);
  }
  String ip() override { return WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String(); }
  String mac() override { return WiFi.macAddress(); }
  void addDetails(JsonObject attributes, bool identifying) override {
    if (WiFi.status() != WL_CONNECTED) return;
    attributes["wifi_channel"] = (int)WiFi.channel();
    // Why the Wi-Fi last went down or failed to join since boot (1.0.2).
    if (lastReason_ > 0) attributes["wifi_disconnect_reason"] = wifiReasonText(lastReason_);
    if (!identifying) return;
    attributes["wifi_ssid"] = WiFi.SSID();
    attributes["wifi_bssid"] = WiFi.BSSIDstr();
  }

 private:
  void join(unsigned long now) {
    if (started_) stopStation();
    WiFi.begin(ssid_.c_str(), password_.c_str());
    applyTxPower();
    started_ = true;
    startedAt_ = now;
  }
  void applyTxPower() {
#if defined(ESP32)
    // Only once the driver runs: before that the setting is refused.
    if (txQuarterDbm_ > 0 && WiFi.getMode() != WIFI_OFF) WiFi.setTxPower((wifi_power_t)txQuarterDbm_);
#endif
  }
  // The driver says why the station left or could not join (it runs on the driver's own task:
  // plain stores only).
  void listen() {
    if (listening_) return;
    listening_ = true;
#if defined(ESP32)
    WiFi.onEvent([this](arduino_event_id_t, arduino_event_info_t info) { noteDrop((int)info.wifi_sta_disconnected.reason); },
                 ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
#else
    disconnected_ = WiFi.onStationModeDisconnected([this](const WiFiEventStationModeDisconnected &event) { noteDrop((int)event.reason); });
#endif
  }
  void noteDrop(int reason) {
    lastReason_ = reason;
    // A failed join counts when it says something about the password or the network (1.0.2);
    // the board's own leave and a lost signal leave the count as it is.
    uint8_t problem = (uint8_t)wifiReasonProblem(reason);
    if (problem == (uint8_t)JoinProblem::None) return;
    if (problem != joinProblem_) {
      joinProblem_ = problem;
      joinRepeats_ = 1;
    } else if (joinRepeats_ < 255) {
      joinRepeats_ = joinRepeats_ + 1;
    }
  }
  static void stopStation() {
#if defined(ESP32) && defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    // Wait until the driver has left "connecting", or the next begin() is refused.
    WiFi.disconnect(false, false, 1000);
#elif defined(ESP32)
    // Core 2.x (PlatformIO espressif32 6.x) has no wait: give the driver the same time.
    WiFi.disconnect(false, false);
    delay(100);
#else
    WiFi.disconnect();
    delay(100);
#endif
  }

  String ssid_, password_;
  WifiScanDriver scan_;
  bool started_ = false;
  unsigned long startedAt_ = 0;
  bool wasUp_ = false, dropped_ = false, listening_ = false;
  unsigned long droppedAt_ = 0;
  volatile int lastReason_ = 0;
  // Since begin() (1.0.2): the last failed join's JoinProblem and how many in a row said it.
  volatile uint8_t joinProblem_ = 0, joinRepeats_ = 0;
  int txQuarterDbm_ = 0;  // the TX power limit in 0.25 dBm (wifi_power_t); 0: the driver's own
#if defined(ESP8266)
  WiFiEventHandler disconnected_;
#endif
  EspTls tls_;
  WiFiClient plain_;
};

}  // namespace iotaps
#endif
