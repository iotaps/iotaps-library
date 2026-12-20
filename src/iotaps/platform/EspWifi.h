// The ESP32 / ESP8266 Wi-Fi network.
#pragma once
#if defined(ESP32) || defined(ESP8266)

#if defined(ESP32)
#include <WiFi.h>
#else
#include <ESP8266WiFi.h>
#endif
#include <time.h>

#include "EspTls.h"

namespace iotaps {

inline int wifiSignalPercent(int rssi) {
  if (rssi <= -100) return 0;
  if (rssi >= -50) return 100;
  return (rssi + 100) * 2;
}

class EspWifiNetwork : public Network {
 public:
  static const unsigned long RETRY_MS = 30000;  // start the association again after this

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
    WiFi.mode(WIFI_STA);
#if defined(ESP32)
    WiFi.setSleep(false);
#else
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
#endif
    WiFi.setAutoReconnect(true);
  }
  bool step(unsigned long now) override {
    if (WiFi.status() == WL_CONNECTED) return true;
    // WL_IDLE_STATUS and WL_DISCONNECTED are how an association still in progress
    // looks. begin() again in that window is what the driver rejects with
    // "sta is connecting, cannot set config", and the association never finishes.
    wl_status_t status = WiFi.status();
    bool inProgress = started_ && (status == WL_IDLE_STATUS || status == WL_DISCONNECTED);
    unsigned long wait = inProgress ? RETRY_MS * 2 : RETRY_MS;
    if (started_ && now - startedAt_ < wait) return false;
    if (started_) stopStation();
    WiFi.begin(ssid_.c_str(), password_.c_str());
    started_ = true;
    startedAt_ = now;
    return false;
  }
  void reset() override {
    tls_.broker().stop();
    stopStation();
    started_ = false;
  }
  String describe() override {
    return "IP " + WiFi.localIP().toString() + ", RSSI " + String((int)WiFi.RSSI()) + " dBm";
  }
  bool trust(const char *pem) override { return tls_.trust(pem); }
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
    if (!identifying) return;
    attributes["wifi_ssid"] = WiFi.SSID();
    attributes["wifi_bssid"] = WiFi.BSSIDstr();
  }

 private:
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
  bool started_ = false;
  unsigned long startedAt_ = 0;
  EspTls tls_;
  WiFiClient plain_;
};

}  // namespace iotaps
#endif
