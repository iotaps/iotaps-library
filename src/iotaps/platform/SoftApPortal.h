// Wi-Fi setup without code: the board opens the hotspot "IoTAPS-<device ID>" and serves
// one small page at http://192.168.4.1 where a phone picks the network and types the password
// and the setup code (on Serial, and on the device's Connect tab). Plain HTTP on the board's
// own hotspot; every step is short, so loop() keeps running. ESP32, ESP8266 and Pico W.
#pragma once

#if defined(ESP8266)
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif

#include "../Ports.h"

namespace iotaps {

class SoftApPortal : public SetupPortal {
 public:
  bool begin(const char *hotspot) override {
#if defined(ARDUINO_ARCH_RP2040)
    WiFi.mode(WIFI_AP);
#else
    WiFi.mode(WIFI_AP_STA);
#endif
    if (!WiFi.softAP(hotspot)) return false;
    server_.begin();
    on_ = true;
    return true;
  }

  bool poll(String &ssid, String &password, String &code) override {
    if (!on_) return false;
    if (!client_) {
      client_ = server_.available();
      if (!client_) return false;
      request_ = "";
      startedAt_ = millis();
    }
    // Reads what has arrived; a request is at most 2 KB and has 2 s to arrive.
    while (client_.available() > 0 && request_.length() < 2048) request_ += (char)client_.read();
    int headerEnd = request_.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
      if (millis() - startedAt_ > 2000 || !client_.connected()) client_.stop();
      return false;
    }
    if (request_.startsWith("POST /save")) {
      int lengthAt = request_.indexOf("Content-Length:");
      long length = lengthAt >= 0 ? request_.substring(lengthAt + 15).toInt() : 0;
      String body = request_.substring(headerEnd + 4);
      if ((long)body.length() < length && millis() - startedAt_ < 2000) return false;  // the rest is on its way
      ssid = field(body, "ssid");
      password = field(body, "password");
      code = field(body, "code");
      return true;  // answer() replies
    }
    reply(200, page(nullptr));
    return false;
  }

  void answer(bool ok, const char *message) override {
    if (!client_) return;
    reply(ok ? 200 : 400, page(message));
  }

  void end() override {
    if (client_) client_.stop();
    server_.stop();
    WiFi.softAPdisconnect(true);
#if !defined(ARDUINO_ARCH_RP2040)
    WiFi.mode(WIFI_STA);
#endif
    on_ = false;
  }

 private:
  static String field(const String &body, const char *name) {
    String key = String(name) + "=";
    int at = 0;
    while (at < (int)body.length()) {
      int end = body.indexOf('&', at);
      if (end < 0) end = body.length();
      if (body.substring(at, at + key.length()) == key) return decode(body.substring(at + key.length(), end));
      at = end + 1;
    }
    return "";
  }

  static String decode(const String &text) {
    String out;
    for (unsigned i = 0; i < text.length(); i++) {
      char c = text[i];
      if (c == '+') {
        out += ' ';
      } else if (c == '%' && i + 2 < text.length()) {
        out += (char)strtol(text.substring(i + 1, i + 3).c_str(), nullptr, 16);
        i += 2;
      } else {
        out += c;
      }
    }
    return out;
  }

  static String escape(const char *text) {
    String out;
    for (const char *c = text; *c; c++) {
      if (*c == '<') out += "&lt;";
      else if (*c == '&') out += "&amp;";
      else if (*c == '"') out += "&quot;";
      else out += *c;
    }
    return out;
  }

  String page(const char *message) {
    String html =
        "<!doctype html><meta name=viewport content='width=device-width'><title>IoTAPS setup</title>"
        "<style>body{font:16px sans-serif;margin:2em auto;max-width:22em;padding:0 1em}input,button{display:block;"
        "width:100%;margin:.3em 0 1em;padding:.5em;font:inherit}</style><h1>Wi-Fi for this device</h1>";
    if (message != nullptr) html += String("<p><b>") + escape(message) + "</b></p>";
    html +=
        "<form method=post action=/save><label>Network<input name=ssid required maxlength=32></label>"
        "<label>Password<input name=password type=password maxlength=64></label>"
        "<label>Setup code<input name=code inputmode=numeric required maxlength=6></label>"
        "<button>Connect</button></form><p>The setup code is on the board's Serial monitor and on the device's "
        "Connect tab in IoTAPS.</p>";
    return html;
  }

  void reply(int status, const String &html) {
    client_.print(status == 200 ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 400 Bad Request\r\n");
    client_.print("Content-Type: text/html; charset=utf-8\r\nConnection: close\r\nContent-Length: ");
    client_.print(html.length());
    client_.print("\r\n\r\n");
    client_.print(html);
    client_.stop();
  }

  WiFiServer server_{80};
  WiFiClient client_;
  String request_;
  unsigned long startedAt_ = 0;
  bool on_ = false;
};

}  // namespace iotaps
