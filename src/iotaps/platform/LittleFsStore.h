// The connection and an update's outcome in LittleFS (ESP8266 and Raspberry Pi Pico W).
// The board needs a flash layout with a file system ("Flash Size ... FS: ...").
#pragma once

#include <ArduinoJson.h>
#include <LittleFS.h>

#include "../Ports.h"

namespace iotaps {

// Readings kept offline: 16 files of up to 4 KB, at most half the free space at boot.
class LittleFsLog : public LogFiles {
 public:
  static constexpr const char *META_FILE = "/iotaps-log.json";
  static constexpr uint8_t SEGMENTS = 16;
  static constexpr size_t MOST = 64UL * 1024UL;
  void measure() {
    FSInfo info;
    size_t free = LittleFS.info(info) && info.totalBytes > info.usedBytes ? info.totalBytes - info.usedBytes : 0;
    capacity_ = free / 2 < MOST ? free / 2 : MOST;
  }
  uint8_t segments() const override { return SEGMENTS; }
  size_t capacity() const override { return capacity_; }
  bool load(uint8_t segment, String &text) override { return read(name(segment).c_str(), text); }
  bool save(uint8_t segment, const String &text) override { return write(name(segment).c_str(), text); }
  bool loadMeta(String &json) override { return read(META_FILE, json) && json.length() > 0; }
  bool saveMeta(const String &json) override { return write(META_FILE, json); }
 private:
  static String name(uint8_t segment) { return String("/iotaps-log-") + segment + ".txt"; }
  static bool read(const char *path, String &text) {
    text = "";
    if (!LittleFS.exists(path)) return true;
    File file = LittleFS.open(path, "r");
    if (!file) return false;
    text = file.readString();
    file.close();
    return true;
  }
  static bool write(const char *path, const String &text) {
    if (text.length() == 0) {
      if (LittleFS.exists(path)) LittleFS.remove(path);
      return true;
    }
    File file = LittleFS.open(path, "w");
    bool saved = file && file.print(text) == text.length();
    if (file) file.close();
    return saved;
  }
  size_t capacity_ = 0;
};

class LittleFsStore : public Store {
 public:
  static constexpr const char *CONNECTION_FILE = "/iotaps-connection.json";
  static constexpr const char *OTA_FILE = "/iotaps-ota.json";
  static constexpr const char *COMMANDS_FILE = "/iotaps-commands.json";
  static constexpr const char *STATS_FILE = "/iotaps-stats.json";
  static constexpr const char *ROTATION_FILE = "/iotaps-rotation.json";
  static constexpr const char *WIFI_FILE = "/iotaps-wifi.json";

  bool begin() override {
    bool ok = LittleFS.begin();
    if (ok) log_.measure();
    return ok;
  }
  LogFiles *logFiles() override { return &log_; }
  bool loadRotation(String &json) override {
    File file = LittleFS.open(ROTATION_FILE, "r");
    if (!file) return false;
    json = file.readString();
    file.close();
    return json.length() > 0;
  }
  bool saveRotation(const String &json) override {
    File file = LittleFS.open(ROTATION_FILE, "w");
    bool saved = file && file.print(json) == json.length();
    if (file) file.close();
    return saved;
  }
  bool loadWifi(String &json) override {
    File file = LittleFS.open(WIFI_FILE, "r");
    if (!file) return false;
    json = file.readString();
    file.close();
    return json.length() > 0;
  }
  bool saveWifi(const String &json) override {
    if (json.length() == 0) return !LittleFS.exists(WIFI_FILE) || LittleFS.remove(WIFI_FILE);
    File file = LittleFS.open(WIFI_FILE, "w");
    bool saved = file && file.print(json) == json.length();
    if (file) file.close();
    return saved;
  }
  bool loadConnection(String &json) override {
    File file = LittleFS.open(CONNECTION_FILE, "r");
    if (!file) return false;
    json = file.readString();
    file.close();
    return json.length() > 0;
  }
  bool saveConnection(const String &json) override {
    File file = LittleFS.open(CONNECTION_FILE, "w");
    bool saved = file && file.print(json) == json.length();
    if (file) file.close();
    return saved;
  }
  void forgetConnection() override { LittleFS.remove(CONNECTION_FILE); }
  bool takeOtaOutcome(String &id, String &status) override {
    if (!LittleFS.exists(OTA_FILE)) return false;
    File file = LittleFS.open(OTA_FILE, "r");
    JsonDocument doc;
    bool ok = file && deserializeJson(doc, file) == DeserializationError::Ok;
    if (file) file.close();
    LittleFS.remove(OTA_FILE);
    if (!ok) return false;
    id = doc["id"] | "";
    status = doc["status"] | "";
    return true;
  }
  bool loadCommands(String &json) override {
    File file = LittleFS.open(COMMANDS_FILE, "r");
    if (!file) return false;
    json = file.readString();
    file.close();
    return json.length() > 0;
  }
  bool saveCommands(const String &json) override {
    File file = LittleFS.open(COMMANDS_FILE, "w");
    bool saved = file && file.print(json) == json.length();
    if (file) file.close();
    return saved;
  }
  bool loadStats(String &json) override {
    File file = LittleFS.open(STATS_FILE, "r");
    if (!file) return false;
    json = file.readString();
    file.close();
    return json.length() > 0;
  }
  bool saveStats(const String &json) override {
    File file = LittleFS.open(STATS_FILE, "w");
    bool saved = file && file.print(json) == json.length();
    if (file) file.close();
    return saved;
  }
  void saveOtaOutcome(const String &id, const String &status) override {
    JsonDocument doc;
    doc["id"] = id;
    doc["status"] = status;
    File file = LittleFS.open(OTA_FILE, "w");
    if (file) {
      serializeJson(doc, file);
      file.close();
    }
  }
 private:
  LittleFsLog log_;
};

}  // namespace iotaps
