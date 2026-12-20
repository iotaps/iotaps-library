// The gateway side of link protocol 1 (src/iotaps/link/LinkCodec.h): one small board (Arduino
// Uno, Nano, Mega... running IoTAPSLink.h) on a serial line, connected to IoTAPS as one device by
// a board that runs this library: an ESP32, an ESP8266 (ESP-01) or Linux (iotaps-gateway).
//
//   #include <IoTAPS.h>
//   #include <IoTAPSGateway.h>
//
//   IoTAPSGateway gateway;
//
//   void setup() {
//     Serial2.begin(115200, SERIAL_8N1, 16, 17);   // the line to the Uno
//     gateway.begin(Serial2);
//     IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, DEVICE_ID, DEVICE_SECRET);
//   }
//   void loop() {
//     gateway.run();
//     IoTAPS.run();
//   }
//
// The gateway holds the device ID, the secret and TLS; the board only speaks frames. Values and
// attributes from the board go to IoTAPS (the latest of each key is kept while IoTAPS is out of
// reach, as for any sketch); every command for the device goes to the board and is sent again
// until the board acknowledges it. The device is online in IoTAPS while the board pings (every
// 5 s); after 15 s without a frame the gateway says "offline" and lets go of the connection,
// and the next frame connects again. Offline, the board keeps running on its own.
#pragma once
#include "IoTAPS.h"
#include "iotaps/link/LinkCodec.h"

// Where the frames come and go: an Arduino Stream (IoTAPSGateway::begin(Stream&)) or anything
// else (the Linux gateway's serial port).
class IoTAPSGatewayPort {
 public:
  virtual ~IoTAPSGatewayPort() {}
  virtual int read() = 0;  // -1: nothing waiting
  virtual void write(const char *bytes, size_t length) = 0;
};

class IoTAPSGateway {
 public:
  static const size_t MAX_TEXT_TO_BOARD = 80;  // IOTAPS_LINK_MAX_TEXT on the board
  static const int MAX_PENDING = 8;            // commands not acknowledged yet, one per key

  ~IoTAPSGateway() {
    if (instance() != this) return;
    instance() = nullptr;
    IoTAPSDefaultRegistrar::handler = previous_;
  }

  // Logs to `log` (Serial by default; nullptr: silent).
  void begin(Stream &stream, Print *log = &Serial) {
    streamPort_.stream = &stream;
    begin(streamPort_, log);
  }
  void begin(IoTAPSGatewayPort &port, Print *log = &Serial) {
    port_ = &port;
    log_ = log;
    instance() = this;
    previous_ = IoTAPSDefaultRegistrar::handler;
    IoTAPSDefaultRegistrar::handler = onCommand;  // every command for this device goes to the board
    iotaps::holdConnection(true);                // offline until the board answers
    frame("R");                                  // a board that started first says hello again
  }
  // Call from loop(), beside IoTAPS.run().
  void run() {
    if (port_ == nullptr) return;
    for (int i = 0; i < 512; i++) {
      int c = port_->read();
      if (c < 0) break;
      if (reader_.feed((char)c)) boardFrame(reader_.body());
    }
    unsigned long now = millis();
    if (alive_ && now - heardAt_ >= iotaps::link::SILENT_AFTER_MS) {
      alive_ = false;
      say("No frame from the board for 15 s: offline in IoTAPS until it answers");
      iotaps::holdConnection(true);
    }
    for (int i = 0; alive_ && i < MAX_PENDING; i++) {
      Pending &p = pending_[i];
      if (p.key.length() == 0 || now - p.sentAt < iotaps::link::RESEND_MS) continue;
      if (p.tries >= iotaps::link::RESEND_TIMES) {
        say(("The board did not take the command for \"" + p.key + "\"").c_str());
        p.key = "";
        continue;
      }
      send(p);
    }
    // Tell the board as soon as IoTAPS is reached or lost (it also learns it from its pings).
    bool connected = IoTAPS.connected();
    if (connected != wasConnected_ && alive_) frame(connected ? "K 1" : "K 0");
    wasConnected_ = connected;
  }
  bool boardAlive() const { return alive_; }
  const String &boardFirmware() const { return firmware_; }
  // Frames from the board that failed their CRC or were too long are dropped; counted here.
  unsigned long framesReceived() const { return received_; }

  // A command for the device (IOTAPS_WRITE_DEFAULT): kept until the board acknowledges it.
  void command(const char *key, const IoTAPSParam &param) {
    Pending *slot = nullptr;
    for (int i = 0; i < MAX_PENDING && slot == nullptr; i++) {
      if (pending_[i].key == key) slot = &pending_[i];
    }
    for (int i = 0; i < MAX_PENDING && slot == nullptr; i++) {
      if (pending_[i].key.length() == 0) slot = &pending_[i];
    }
    if (slot == nullptr) {
      // Full: the oldest gives way (its key's newer value is what matters).
      slot = &pending_[0];
      for (int i = 1; i < MAX_PENDING; i++) {
        if (pending_[i].sentAt < slot->sentAt) slot = &pending_[i];
      }
    }
    slot->key = key;
    slot->kind = param.isBool() ? 'b' : param.isNumber() ? 'n' : 's';
    slot->value = param.asStr();
    if (slot->value.length() > MAX_TEXT_TO_BOARD) {
      say(("The command for \"" + String(key) + "\" is longer than the board takes: cut").c_str());
      slot->value = slot->value.substring(0, MAX_TEXT_TO_BOARD);
    }
    slot->tries = 0;
    slot->sentAt = 0;
    if (alive_) send(*slot);
  }

 private:
  struct Pending {
    String key, value;
    char kind = 's';
    unsigned long sentAt = 0;
    uint8_t tries = 0;
  };
  class StreamPort : public IoTAPSGatewayPort {
   public:
    Stream *stream = nullptr;
    int read() override { return stream->available() > 0 ? stream->read() : -1; }
    void write(const char *bytes, size_t length) override { stream->write((const uint8_t *)bytes, length); }
  };
  struct Put {
    String *out;
    void operator()(char c) const { *out += c; }
  };

  static IoTAPSGateway *&instance() {
    static IoTAPSGateway *one = nullptr;
    return one;
  }
  static void onCommand(const char *key, const IoTAPSParam &param) {
    if (instance() != nullptr) instance()->command(key, param);
  }
  void say(const char *text) {
    if (log_ != nullptr) log_->println(text);
  }
  void frame(const char *head, const char *text = nullptr) {
    String out;
    iotaps::link::LineWriter<Put> writer(Put{&out});
    writer.raw(head);
    if (text != nullptr) writer.text(text);
    writer.end();
    port_->write(out.c_str(), out.length());
  }
  void send(Pending &p) {
    String head = "C " + p.key + " " + String(p.kind);
    frame(head.c_str(), p.value.c_str());
    p.sentAt = millis() | 1;
    p.tries++;
  }
  void boardFrame(char *body) {
    received_++;
    heardAt_ = millis();
    if (!alive_) {
      alive_ = true;
      say("The board answers: connecting to IoTAPS");
      iotaps::holdConnection(false);
      for (int i = 0; i < MAX_PENDING; i++) {
        if (pending_[i].key.length() > 0) send(pending_[i]);
      }
    }
    char type = body[0];
    if (type == '\0') return;
    char *rest = body[1] == ' ' ? body + 2 : body + 1;
    switch (type) {
      case 'H':
        firmware_ = rest;
        IoTAPS.setAttribute("link_board", firmware_);
        say(("Board: " + firmware_).c_str());
        break;
      case 'P':
        frame(IoTAPS.connected() ? "K 1" : "K 0");
        break;
      case 'W': {
        char *space = strchr(rest, ' ');
        if (space == nullptr || space[1] == '\0') return;
        *space = '\0';
        const char *key = rest;
        char kind = space[1];
        const char *value = space + 2;
        if (kind == 'b') {
          IoTAPS.virtualWrite(key, strcmp(value, "0") != 0);
        } else if (kind == 'i') {
          IoTAPS.virtualWrite(key, (long long)strtoll(value, nullptr, 10));
        } else if (kind == 'd') {
          IoTAPS.virtualWrite(key, atof(value));
        } else {
          IoTAPS.virtualWrite(key, String(value));
        }
        break;
      }
      case 'A': {
        char *space = strchr(rest, ' ');
        if (space == nullptr) return;
        *space = '\0';
        IoTAPS.setAttribute(rest, String(space + 1));
        break;
      }
      case 'k':
        for (int i = 0; i < MAX_PENDING; i++) {
          if (pending_[i].key == rest) pending_[i].key = "";
        }
        break;
      case 'S':
        IoTAPS.syncVirtual(rest);
        break;
      default:
        break;
    }
  }

  void (*previous_)(const char *, const IoTAPSParam &) = nullptr;
  IoTAPSGatewayPort *port_ = nullptr;
  Print *log_ = nullptr;
  StreamPort streamPort_;
  iotaps::link::LineReader<1200> reader_;
  Pending pending_[MAX_PENDING];
  String firmware_;
  unsigned long heardAt_ = 0, received_ = 0;
  bool alive_ = false, wasConnected_ = false;
};
