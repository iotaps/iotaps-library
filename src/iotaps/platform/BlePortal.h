// Wi-Fi setup over Bluetooth LE (ESP32 family): the board advertises "IoTAPS-<device ID>"
// with one GATT service, and the device's Connect tab (Chrome with Web Bluetooth, Android or
// desktop) sends the network, its password and the 6-digit setup code. The same request and the
// same setup code as the hotspot page (SoftApPortal.h); the library checks both the same way.
//
// Characteristics (UUIDs also in web/src/lib/ble-setup.ts):
//   device ID  read             "dev_7k2m9qx4hp"
//   request    write            {"ssid":"...","password":"...","code":"123456"}, at most 200 bytes
//   status     read, notify     {"state":"ready|checking|saved|refused","message":"..."}
//   networks   read             ["home","office",...]: the strongest networks of the last scan
// The request is taken on the Bluetooth stack's task and handed to the library's next step, so
// nothing here waits for a phone. After a save the Bluetooth stack is stopped and its memory freed.
#pragma once
#include <ArduinoJson.h>
#include <BLE.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include "../Ports.h"

namespace iotaps {

#define IOTAPS_BLE_SERVICE "8f6a1d00-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_DEVICE_ID "8f6a1d01-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_REQUEST "8f6a1d02-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_STATUS "8f6a1d03-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_NETWORKS "8f6a1d04-5b1c-4c8e-9b2e-1a0f7e3d2c01"

class BlePortal : public SetupPortal {
 public:
  static const size_t MAX_REQUEST = 200;

  bool begin(const char *name) override {
    if (on_) return true;
    if (!BLE.begin(name)) return false;
    BLEServer server = BLE.createServer();
    if (!server) return fail();
    server.onDisconnect([](BLEServer s, const BLEConnInfo &, uint8_t) { s.startAdvertising(); });
    BLEService service = server.createService(BLEUUID(IOTAPS_BLE_SERVICE));
    if (!service) return fail();
    String deviceId = name;
    if (deviceId.startsWith("IoTAPS-")) deviceId = deviceId.substring(7);
    BLECharacteristic id = service.createCharacteristic(BLEUUID(IOTAPS_BLE_DEVICE_ID), BLEProperty::Read, BLEPermission::ReadOpen);
    request_ = service.createCharacteristic(BLEUUID(IOTAPS_BLE_REQUEST), BLEProperty::Write, BLEPermission::WriteOpen);
    status_ = service.createCharacteristic(BLEUUID(IOTAPS_BLE_STATUS), BLEProperty::Read | BLEProperty::Notify, BLEPermission::ReadOpen);
    networks_ = service.createCharacteristic(BLEUUID(IOTAPS_BLE_NETWORKS), BLEProperty::Read, BLEPermission::ReadOpen);
    if (!id || !request_ || !status_ || !networks_) return fail();
    id.setValue(deviceId);
    networks_.setValue(String("[]"));
    setStatus("ready", "Send the Wi-Fi and the setup code.");
    request_.onWrite([this](BLECharacteristic c, const BLEConnInfo &) { take(c); });
    if (!server.start()) return fail();
    BLEAdvertising adv = BLE.getAdvertising();
    adv.addServiceUUID(BLEUUID(IOTAPS_BLE_SERVICE));
    if (!adv.start()) return fail();
    // The nearby networks, for the page's list; the scan runs on its own.
    WiFi.scanNetworks(true);
    scanned_ = false;
    on_ = true;
    return true;
  }

  bool poll(String &ssid, String &password, String &code) override {
    if (!on_) return false;
    if (!scanned_) publishNetworks();
    String body;
    portENTER_CRITICAL(&lock_);
    if (pending_) {
      body = received_;
      pending_ = false;
    }
    portEXIT_CRITICAL(&lock_);
    if (body.length() == 0) return false;
    JsonDocument doc;
    if (deserializeJson(doc, body.c_str(), body.length()) || !doc.is<JsonObject>()) {
      setStatus("refused", "The request is not JSON.");
      return false;
    }
    ssid = (const char *)(doc["ssid"] | "");
    password = (const char *)(doc["password"] | "");
    code = (const char *)(doc["code"] | "");
    setStatus("checking", "Checking...");
    return true;  // answer() tells the phone
  }

  void answer(bool ok, const char *message) override {
    if (on_) setStatus(ok ? "saved" : "refused", message);
  }

  void end() override {
    if (!on_) return;
    on_ = false;
    // Once, after a save: a moment for the "saved" notification to leave before the link goes.
    delay(200);
    BLE.end(true);
  }

 private:
  bool fail() {
    BLE.end(true);
    return false;
  }

  void take(BLECharacteristic &c) {
    size_t length = 0;
    const uint8_t *data = c.getValue(&length);
    if (data == nullptr || length == 0 || length > MAX_REQUEST) {
      setStatus("refused", "The request is empty or too long.");
      return;
    }
    String body;
    body.reserve(length);
    for (size_t i = 0; i < length; i++) body += (char)data[i];
    portENTER_CRITICAL(&lock_);
    received_ = body;
    pending_ = true;
    portEXIT_CRITICAL(&lock_);
  }

  void setStatus(const char *state, const char *message) {
    JsonDocument doc;
    doc["state"] = state;
    doc["message"] = message;
    String json;
    serializeJson(doc, json);
    status_.setValue(json);
    status_.notify();
  }

  void publishNetworks() {
    int found = WiFi.scanComplete();
    if (found == WIFI_SCAN_RUNNING) return;
    scanned_ = true;
    JsonDocument doc;
    JsonArray names = doc.to<JsonArray>();
    for (int i = 0; i < found && names.size() < 10; i++) {
      String name = WiFi.SSID(i);
      if (name.length() == 0 || name.length() > 32) continue;
      names.add(name);
      if (measureJson(doc) > 480) {  // one read of a 512-byte value
        names.remove(names.size() - 1);
        break;
      }
    }
    if (found >= 0) WiFi.scanDelete();
    String list;
    serializeJson(doc, list);
    networks_.setValue(list);
  }

  BLECharacteristic request_;
  BLECharacteristic status_;
  BLECharacteristic networks_;
  portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
  String received_;
  bool pending_ = false;
  bool scanned_ = false;
  bool on_ = false;
};

}  // namespace iotaps
