// Wi-Fi setup over Bluetooth LE (ESP32 family): the board advertises "IoTAPS-<device ID>"
// with one GATT service, and the device's Connect tab (Chrome with Web Bluetooth, Android or
// desktop) sends the network, its password and the 6-digit setup code. The same request and the
// same setup code as the hotspot page (SoftApPortal.h); the library checks both the same way.
//
// Characteristics (UUIDs also in web/src/lib/ble-setup.ts):
//   device ID  read             "dev_7k2m9qx4hp"
//   request    write            {"ssid":"...","password":"...","code":"123456"}, at most 200 bytes
//   status     read, notify     {"state":"ready|checking|saved|refused","detail":"...","message":"..."}
//   networks   read             ["home","office",...]: the strongest networks of the last scan
//   info       read             {"proto":1,"device","name","chip","fw","sdk","features","security"}
//   command    write            "rescan", or "identify" (the status LED flashes white)
//   scan       read, notify     {"scanning":false,"networks":[{"ssid","rssi","auth","ch"[,"saved"]}]}
//   session    read, write      the board's half of a sealed session (48 bytes); the console writes its own
//   sealed     write, read, notify  a sealed request; the sealed answer to it
// info, command and scan came with 1.0.2 (protocol 1, BleGatt.h); a console that finds no info
// talks to a 1.0.1 board. session and sealed too (security 1, BleSession.h): a 1.0.2 console seals
// the request, so the Wi-Fi's name and password, and every answer about them, are never in clear
// text on the air; the plain request stays for the consoles of 1.0.1. The status's "detail" (1.0.2) says which answer it is (Ports.h
// SetupState: "connecting", "wrong_password", "locked"...) with "ssid", "wait_s" and "ip" as the
// setup page has them; "state" keeps the four values of 1.0.1, so an older console reads each new
// refusal as "refused" and Connecting as still checking. A notification carries the whole value
// when the connection's MTU has room for it, else {"state"} or {"scanning"} alone: a 1.0.2 console
// reads the value after each one (a long read, up to 512 bytes).
// The request and commands are taken on the Bluetooth stack's task and handed to the library's
// next step, so nothing here waits for a phone. The networks come from the scans the hotspot page
// shares when both are on (WifiScan.h). After setup the stack stops but keeps its memory, so
// Bluetooth opens again when the Wi-Fi is lost again (1.0.2; before, only after a restart).
#pragma once
#include <ArduinoJson.h>
#include <BLE.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include "../BleGatt.h"
#include "../BleSession.h"
#include "../NetworkScan.h"
#include "../Ports.h"
#include "BleCrypto.h"
#include "EspTls.h"
#include "WifiScan.h"

namespace iotaps {

#define IOTAPS_BLE_SERVICE "8f6a1d00-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_DEVICE_ID "8f6a1d01-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_REQUEST "8f6a1d02-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_STATUS "8f6a1d03-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_NETWORKS "8f6a1d04-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_INFO "8f6a1d05-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_COMMAND "8f6a1d06-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_SCAN "8f6a1d07-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_SESSION "8f6a1d08-5b1c-4c8e-9b2e-1a0f7e3d2c01"
#define IOTAPS_BLE_SEALED "8f6a1d09-5b1c-4c8e-9b2e-1a0f7e3d2c01"

class BlePortal : public SetupPortal, ScanUser {
 public:
  static const size_t MAX_REQUEST = 200;
  static const size_t MAX_SEALED = MAX_REQUEST + BleSession::OVERHEAD;
  static const size_t MAX_COMMAND = 16;
  static const unsigned long IDENTIFY_MS = 10000;

  bool begin(const SetupInfo &info) override {
    if (on_) return true;
    // The TLS reserve's 48 KB, for the stack while it runs (1.0.3): no handshake happens in setup.
    ReservedClient::lend();
    if (!BLE.begin(info.hotspot)) {
      ReservedClient::hold();
      return false;
    }
    BLE.setMTU(517);  // the most a phone may ask for; the values still fit 23 with a long read
    server_ = BLE.createServer();
    if (!server_) return fail();
    server_.advertiseOnDisconnect(true);
    // The service, 9 characteristics of two handles each and 3 notification descriptors: 22.
    BLEService service = server_.createService(BLEUUID(IOTAPS_BLE_SERVICE), 24);
    if (!service) return fail();
    BLECharacteristic id = service.createCharacteristic(BLEUUID(IOTAPS_BLE_DEVICE_ID), BLEProperty::Read, BLEPermission::ReadOpen);
    request_ = service.createCharacteristic(BLEUUID(IOTAPS_BLE_REQUEST), BLEProperty::Write, BLEPermission::WriteOpen);
    status_ = service.createCharacteristic(BLEUUID(IOTAPS_BLE_STATUS), BLEProperty::Read | BLEProperty::Notify, BLEPermission::ReadOpen);
    names_ = service.createCharacteristic(BLEUUID(IOTAPS_BLE_NETWORKS), BLEProperty::Read, BLEPermission::ReadOpen);
    BLECharacteristic about = service.createCharacteristic(BLEUUID(IOTAPS_BLE_INFO), BLEProperty::Read, BLEPermission::ReadOpen);
    command_ = service.createCharacteristic(BLEUUID(IOTAPS_BLE_COMMAND), BLEProperty::Write, BLEPermission::WriteOpen);
    scan_ = service.createCharacteristic(BLEUUID(IOTAPS_BLE_SCAN), BLEProperty::Read | BLEProperty::Notify, BLEPermission::ReadOpen);
    session_ = service.createCharacteristic(BLEUUID(IOTAPS_BLE_SESSION), BLEProperty::Read | BLEProperty::Write,
                                            BLEPermission::ReadOpen | BLEPermission::WriteOpen);
    sealed_ = service.createCharacteristic(BLEUUID(IOTAPS_BLE_SEALED), BLEProperty::Write | BLEProperty::Read | BLEProperty::Notify,
                                           BLEPermission::ReadOpen | BLEPermission::WriteOpen);
    if (!id || !request_ || !status_ || !names_ || !about || !command_ || !scan_ || !session_ || !sealed_) return fail();
    id.setValue(String(info.device));
    keyCount_ = 0;
    if (info.nextSetupKey != nullptr) memcpy(keys_[keyCount_++], info.nextSetupKey, 32);
    if (info.setupKey != nullptr) memcpy(keys_[keyCount_++], info.setupKey, 32);
    String json;
    bleInfoJson(info, info.identify, keyCount_ > 0, json);
    about.setValue(json);
    asker_ = Asker::Plain;
    keyed_.end();
    keyed_.renew(crypto_);
    session_.setValue(keyed_.half(), BleSession::HALF);
    sealed_.setValue((const uint8_t *)"", 0);
    names_.setValue(String("[]"));
    saved_ = info.saved;
    list_ = "";
    scanning_ = true;  // asked for below
    fresh_ = false;
    setScan();
    SetupAnswer ready = {SetupState::Ready, "Send the Wi-Fi and the setup code.", "", 0, ""};
    setStatus(ready);
    request_.onWrite([this](BLECharacteristic c, const BLEConnInfo &) { take(c); });
    command_.onWrite([this](BLECharacteristic c, const BLEConnInfo &) { takeCommand(c); });
    session_.onWrite([this](BLECharacteristic c, const BLEConnInfo &) { takeHalf(c); });
    sealed_.onWrite([this](BLECharacteristic c, const BLEConnInfo &) { takeSealed(c); });
    if (!server_.start()) return fail();
    BLEAdvertising adv = BLE.getAdvertising();
    adv.addServiceUUID(BLEUUID(IOTAPS_BLE_SERVICE));
    if (!adv.start()) return fail();
    setupScan().scan.join(this);
    setupScan().scan.want();  // the networks nearby, for the Connect tab's list
    on_ = true;
    return true;
  }

  bool poll(String &ssid, String &password, String &code) override {
    if (!on_) return false;
    BleCommand command = nextCommand();
    if (command == BleCommand::Identify) identifyBoard(IDENTIFY_MS);
    SetupScan &shared = setupScan();
    if (command == BleCommand::Rescan) shared.scan.want();
    shared.step();  // here, not in serve(): no scan starts while the board tries a network
    bool busy = shared.scan.busy();
    if (busy != scanning_ || fresh_) {
      scanning_ = busy;
      fresh_ = false;
      setScan();
    }
    // A console's half of a sealed session first: its request may follow at once (1.0.2).
    uint8_t half[BleSession::HALF];
    bool halfCame = false;
    portENTER_CRITICAL(&lock_);
    if (halfPending_) {
      memcpy(half, theirHalf_, sizeof(half));
      halfPending_ = false;
      halfCame = true;
    }
    portEXIT_CRITICAL(&lock_);
    if (halfCame) {
      bool keyed = keyed_.accept(half, keys_, keyCount_);
      keyed_.renew(crypto_);  // a half is spent on one console
      session_.setValue(keyed_.half(), BleSession::HALF);
      if (!keyed) {
        SetupAnswer refused = {SetupState::Invalid, "The board could not start an encrypted session. Find it again.", "", 0, ""};
        answerPlain(refused);
      }
    }
    String body;
    uint8_t frame[MAX_SEALED];
    size_t frameLength = 0;
    portENTER_CRITICAL(&lock_);
    if (sealedLength_ > 0) {
      memcpy(frame, sealedFrame_, sealedLength_);
      frameLength = sealedLength_;
      sealedLength_ = 0;
    } else if (pending_) {
      body = received_;
      pending_ = false;
    }
    portEXIT_CRITICAL(&lock_);
    bool sealed = frameLength > 0;
    if (sealed && !unseal(frame, frameLength, body)) return false;
    if (body.length() == 0) return false;
    asker_ = sealed ? Asker::Sealed : Asker::Plain;
    JsonDocument doc;
    if (deserializeJson(doc, body.c_str(), body.length()) || !doc.is<JsonObject>()) {
      SetupAnswer invalid = {SetupState::Invalid, "The request is not JSON.", "", 0, ""};
      setStatus(invalid);
      return false;
    }
    ssid = (const char *)(doc["ssid"] | "");
    password = (const char *)(doc["password"] | "");
    code = (const char *)(doc["code"] | "");
    SetupAnswer checking = {SetupState::Checking, "Checking...", "", 0, ""};
    setStatus(checking);
    return true;  // answer() tells the phone
  }

  // While the board tries a network: Identify still flashes; a Rescan waits for poll().
  void serve() override {
    if (!on_) return;
    portENTER_CRITICAL(&lock_);
    bool identify = commanded_ == BleCommand::Identify;
    if (identify) commanded_ = BleCommand::None;
    portEXIT_CRITICAL(&lock_);
    if (identify) identifyBoard(IDENTIFY_MS);
  }

  // Connecting while the board joins the network (at most 20 s), then the outcome (1.0.2).
  void answer(const SetupAnswer &answer) override {
    if (on_) setStatus(answer);
  }

  void end() override {
    if (!on_) return;
    on_ = false;
    setupScan().leave(this);
    keyed_.end();
    memset(keys_, 0, sizeof(keys_));
    keyCount_ = 0;
    portENTER_CRITICAL(&lock_);
    halfPending_ = false;
    sealedLength_ = 0;
    memset(sealedFrame_, 0, sizeof(sealedFrame_));
    portEXIT_CRITICAL(&lock_);
    // A moment for the last notification to leave before the link goes.
    delay(200);
    BLE.end(false);  // the controller keeps its memory, so Bluetooth can open again in this run
    ReservedClient::hold();  // the TLS reserve back before the board connects (1.0.3)
  }

 private:
  bool fail() {
    BLE.end(false);
    ReservedClient::hold();
    return false;
  }

  void take(BLECharacteristic &c) {
    size_t length = 0;
    const uint8_t *data = c.getValue(&length);
    if (data == nullptr || length == 0 || length > MAX_REQUEST) {
      // A plain request's answer, plain: only the library's step seals, so no two answers share a counter.
      SetupAnswer invalid = {SetupState::Invalid, "The request is empty or too long.", "", 0, ""};
      answerPlain(invalid);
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

  void takeCommand(BLECharacteristic &c) {
    size_t length = 0;
    const uint8_t *data = c.getValue(&length);
    BleCommand command = length <= MAX_COMMAND ? bleCommandOf(data, length) : BleCommand::None;
    if (command == BleCommand::None) return;
    portENTER_CRITICAL(&lock_);
    commanded_ = command;
    portEXIT_CRITICAL(&lock_);
  }

  void takeHalf(BLECharacteristic &c) {
    size_t length = 0;
    const uint8_t *data = c.getValue(&length);
    if (data == nullptr || length != BleSession::HALF) return;
    portENTER_CRITICAL(&lock_);
    memcpy(theirHalf_, data, BleSession::HALF);
    halfPending_ = true;
    portEXIT_CRITICAL(&lock_);
  }

  void takeSealed(BLECharacteristic &c) {
    size_t length = 0;
    const uint8_t *data = c.getValue(&length);
    if (data == nullptr || length < BleSession::OVERHEAD || length > MAX_SEALED) return;
    portENTER_CRITICAL(&lock_);
    memcpy(sealedFrame_, data, length);
    sealedLength_ = length;
    portEXIT_CRITICAL(&lock_);
  }

  BleCommand nextCommand() {
    portENTER_CRITICAL(&lock_);
    BleCommand command = commanded_;
    commanded_ = BleCommand::None;
    portEXIT_CRITICAL(&lock_);
    return command;
  }

  // The whole value to each connection whose MTU has room for it, else the short note.
  void tell(BLECharacteristic &c, const String &value, const String &note) {
    for (const BLEConnInfo &conn : server_.getConnections()) {
      bool fits = conn.getMTU() >= 3 && value.length() <= (size_t)(conn.getMTU() - 3);
      const String &sent = fits ? value : note;
      c.notify(conn.getHandle(), (const uint8_t *)sent.c_str(), sent.length());
    }
  }

  // The answer to the request at hand: sealed for a sealed one, so it reaches the console only.
  void setStatus(const SetupAnswer &answer) {
    if (asker_ == Asker::Sealed && keyed_.opened()) {
      answerSealed(answer);
      return;
    }
    answerPlain(answer);
  }

  void answerPlain(const SetupAnswer &answer) {
    String json, note;
    bleStatusJson(answer, json);
    bleStatusNote(answer.state, note);
    status_.setValue(json);
    tell(status_, json, note);
  }

  void answerSealed(const SetupAnswer &answer) {
    String json;
    bleStatusJson(answer, json, BLE_VALUE_MAX - BleSession::OVERHEAD);
    uint8_t frame[BLE_VALUE_MAX];
    if (json.length() + BleSession::OVERHEAD > sizeof(frame)) return;
    if (!keyed_.seal(crypto_, (const uint8_t *)json.c_str(), json.length(), frame)) return;
    size_t length = json.length() + BleSession::OVERHEAD;
    sealed_.setValue(frame, length);
    // The whole frame where the MTU has room for it, else its counter: the console reads it then.
    for (const BLEConnInfo &conn : server_.getConnections()) {
      bool fits = conn.getMTU() >= 3 && length <= (size_t)(conn.getMTU() - 3);
      sealed_.notify(conn.getHandle(), frame, fits ? length : BleSession::COUNTER);
    }
  }

  // A sealed request's text into `body`; false, with the reason in the plain status, when it does
  // not open (a key from another secret, played back, or no session). The console words that
  // answer itself: on a sealed link only such a failure comes in clear.
  bool unseal(uint8_t *frame, size_t length, String &body) {
    uint8_t text[MAX_REQUEST + 1];
    bool opened = length >= BleSession::OVERHEAD && length - BleSession::OVERHEAD <= MAX_REQUEST && keyed_.open(crypto_, frame, length, text);
    memset(frame, 0, length);
    if (!opened) {
      SetupAnswer refused = {SetupState::Invalid, "The board could not decrypt the request: its device key may not be the one IoTAPS has.", "", 0,
                             ""};
      answerPlain(refused);
      return false;
    }
    text[length - BleSession::OVERHEAD] = 0;
    body = (const char *)text;  // JSON text: no zero byte inside
    memset(text, 0, sizeof(text));
    return true;
  }

  void setScan() {
    String json, note;
    bleScanJson(scanning_, list_, json);
    bleScanNote(scanning_, note);
    scan_.setValue(json);
    tell(scan_, json, note);
  }

  // A scan's results (1.0.2): the list with signal, security and channel, and the names alone
  // for the consoles of 1.0.1 (at most 10, as then).
  void scanned(ScanSource &found) override {
    scanListJson(found, saved_.c_str(), SCAN_BLE_LIMIT, list_);
    String names;
    scanNamesJson(found, 10, SCAN_BLE_LIMIT, names);
    names_.setValue(names);
    fresh_ = true;
  }

  BLEServer server_;
  BLECharacteristic request_;
  BLECharacteristic status_;
  BLECharacteristic names_;
  BLECharacteristic command_;
  BLECharacteristic scan_;
  BLECharacteristic session_;
  BLECharacteristic sealed_;
  // The sealed session (1.0.2): its keys, the console's half and sealed request as the stack hands
  // them over, and who asked the request at hand.
  enum class Asker : uint8_t { Plain, Sealed };
  EspBleCrypto crypto_;
  BleSession keyed_;
  uint8_t keys_[BleSession::MAX_KEYS][32] = {};
  uint8_t keyCount_ = 0;
  uint8_t theirHalf_[BleSession::HALF] = {};
  bool halfPending_ = false;
  uint8_t sealedFrame_[MAX_SEALED] = {};
  size_t sealedLength_ = 0;  // 0: none waiting
  Asker asker_ = Asker::Plain;
  portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
  String received_;
  bool pending_ = false;
  BleCommand commanded_ = BleCommand::None;
  String saved_, list_;
  bool scanning_ = false, fresh_ = false;
  bool on_ = false;
};

}  // namespace iotaps
