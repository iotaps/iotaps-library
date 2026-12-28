// IoTAPS on boards without room for TLS (Arduino Uno, Nano, Mega, Leonardo, Pro Mini): the
// same sketch API over a serial line to the IoTAPS gateway (iotaps-gateway on a PC or a
// Raspberry Pi), which holds the device's connection and talks to IoTAPS over TLS. The board
// never sends anything to the internet itself and holds no secret.
//
//   #include <IoTAPS.h>                    // on an AVR board this is IoTAPSLink.h
//
//   IOTAPS_WRITE(V10) { digitalWrite(13, param.asInt()); IoTAPS.virtualWrite(V10, param.asInt()); }
//
//   void setup() {
//     Serial.begin(115200);                // the line to the gateway (USB on an Uno)
//     IoTAPS.begin(Serial);                // or IoTAPS.begin(ssid, password, config) unchanged:
//   }                                      // the connection then lives on the gateway
//   void loop() { IoTAPS.run(); }
//
// What runs here: values (virtualWrite, sent at once; the gateway batches them), attributes,
// commands (IOTAPS_WRITE, IOTAPS_WRITE_DEFAULT, onWrite with a plain function), syncVirtual,
// IOTAPS_CONNECTED / IOTAPS_DISCONNECTED (IoTAPS reached through the gateway, or not), the
// terminal and timers. Every minute the board sends board_uptime_s and, on AVR,
// board_free_ram_bytes. A ping every 5 s tells the gateway the board is alive; the gateway
// shows the device offline in IoTAPS when the pings stop. Not here: setup over USB, updates
// over the air, the Time input parser. Text commands longer than
// IOTAPS_LINK_MAX_TEXT (80) characters are cut by the gateway.
//
// Lines that are not frames (Serial.println from the sketch) are ignored by the gateway, so
// debug output on the same port does no harm.
#pragma once

#include <Arduino.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "IoTAPSPins.h"
#include "iotaps/Logo.h"
#include "iotaps/link/LinkCodec.h"

#if defined(__AVR__)
#include <avr/wdt.h>
#endif

#define IOTAPS_VERSION "1.0.2"
#define IOTAPS_UNIVERSAL 1
#define IOTAPS_LINK_BOARD 1
#ifndef IOTAPS_LINK_MAX_TEXT
#define IOTAPS_LINK_MAX_TEXT 80
#endif
#ifndef IOTAPS_MAX_TIMERS
#define IOTAPS_MAX_TIMERS 8
#endif
#ifndef IOTAPS_LINK_HANDLERS
#define IOTAPS_LINK_HANDLERS 4
#endif
// The #define style (Library v1): IOTAPS_FIRMWARE names the firmware here too; the device ID and
// the secret live on the gateway.
#if defined(IOTAPS_FIRMWARE)
#define IOTAPS_LINK_FIRMWARE IOTAPS_FIRMWARE
#else
#define IOTAPS_LINK_FIRMWARE "iotaps-link " IOTAPS_VERSION
#endif

// Accepted so a Tier 1 sketch compiles unchanged; on a link board only `firmware` is used (the
// connection lives on the gateway).
struct IoTAPSConfig {
  const char *deviceName = "";
  const char *host = "";
  uint16_t port = 0;
  const char *clientId = "";
  const char *username = "";
  const char *password = "";
  const char *topic = "";
  const char *rootCa = "";
  const char *firmware = IOTAPS_LINK_FIRMWARE;
  const char *board = "";
  int ledPin = -1;
  bool ledActiveLow = false;
  unsigned long publishIntervalMs = 1000;
  bool log = true;
  bool showLogo = true;
  uint16_t heartbeatSeconds = 120;
  uint16_t keepAliveSeconds = 45;
  unsigned long replyTimeoutMs = 8000;
  long linkTimeoutMs = -1;
  unsigned long offlineRestartMs = 0;
  bool httpClockFallback = true;
  uint8_t maxQueuedCommands = 16;
  uint8_t maxRemembered = 32;
  unsigned long tcpTimeoutMs = 5000;
  uint16_t tlsHandshakeSeconds = 15;
  bool backgroundNetwork = true;
};

// A command's value (valid while the handler runs), or one comma-separated field of it.
class IoTAPSParam {
 public:
  enum Kind : uint8_t { Text, Boolean, Number };
  IoTAPSParam(const char *text, Kind kind = Text) : text_(text), kind_(kind) { field_[0] = '\0'; }
  Kind kind() const { return kind_; }
  bool isBool() const { return kind_ == Boolean; }
  bool isNumber() const { return kind_ == Number; }
  bool isText() const { return kind_ == Text; }
  const char *asStr() const { return text_; }
  const char *asString() const { return text_; }
  int asInt() const { return (int)asLong(); }
  long asLong() const {
    if (strcmp(text_, "true") == 0) return 1;
    for (const char *p = text_; *p; p++) {
      if (*p == '.' || *p == 'e' || *p == 'E') return (long)atof(text_);
    }
    return atol(text_);
  }
  float asFloat() const { return (float)asDouble(); }
  double asDouble() const { return strcmp(text_, "true") == 0 ? 1 : atof(text_); }
  bool asBool() const { return asDouble() != 0; }
  bool isEmpty() const { return text_[0] == '\0'; }
  size_t count() const {
    if (isEmpty()) return 0;
    size_t n = 1;
    for (const char *p = text_; *p; p++) n += *p == ',';
    return n;
  }
  IoTAPSParam operator[](size_t index) const {
    IoTAPSParam out("");
    const char *p = text_;
    for (size_t i = 0; i < index && p; i++) {
      p = strchr(p, ',');
      if (p) p++;
    }
    if (p == nullptr) return out;
    while (*p == ' ') p++;
    size_t n = 0;
    while (p[n] && p[n] != ',' && n < sizeof(out.field_) - 1) {
      out.field_[n] = p[n];
      n++;
    }
    while (n > 0 && out.field_[n - 1] == ' ') n--;
    out.field_[n] = '\0';
    out.text_ = nullptr;  // points at field_ once copied
    return out;
  }
  IoTAPSParam(const IoTAPSParam &other) : text_(other.text_), kind_(other.kind_) {
    memcpy(field_, other.field_, sizeof(field_));
    if (text_ == nullptr) text_ = field_;
  }

 private:
  const char *text_;
  Kind kind_;
  char field_[16];
};

typedef void (*IoTAPSWriteHandler)(const IoTAPSParam &);

struct IoTAPSWriteRegistrar {
  IoTAPSWriteRegistrar(const char *key, void (*handler)(const IoTAPSParam &)) : key(key), handler(handler), next(head) {
    head = this;
  }
  const char *key;
  void (*handler)(const IoTAPSParam &);
  IoTAPSWriteRegistrar *next;
  static IoTAPSWriteRegistrar *head;
};

struct IoTAPSEventRegistrar {
  enum Event : uint8_t { Connected, Disconnected };
  IoTAPSEventRegistrar(Event event, void (*handler)()) : event(event), handler(handler), next(head) { head = this; }
  Event event;
  void (*handler)();
  IoTAPSEventRegistrar *next;
  static IoTAPSEventRegistrar *head;
};

struct IoTAPSDefaultRegistrar {
  explicit IoTAPSDefaultRegistrar(void (*h)(const char *, const IoTAPSParam &)) { handler = h; }
  static void (*handler)(const char *key, const IoTAPSParam &);
};

// Header-only: the statics live in the sketch (one definition, weak, whichever file includes it).
__attribute__((weak)) IoTAPSWriteRegistrar *IoTAPSWriteRegistrar::head = nullptr;
__attribute__((weak)) IoTAPSEventRegistrar *IoTAPSEventRegistrar::head = nullptr;
__attribute__((weak)) void (*IoTAPSDefaultRegistrar::handler)(const char *, const IoTAPSParam &) = nullptr;

#define IOTAPS_WRITE(key)                                                                     \
  static void iotaps_write_##key(const IoTAPSParam &param);                                   \
  static IoTAPSWriteRegistrar iotaps_write_registrar_##key(#key, iotaps_write_##key);         \
  static void iotaps_write_##key(const IoTAPSParam &param)
#define IOTAPS_WRITE_DEFAULT()                                                                \
  static void iotaps_write_default(const char *key, const IoTAPSParam &param);               \
  static IoTAPSDefaultRegistrar iotaps_write_default_registrar(iotaps_write_default);         \
  static void iotaps_write_default(const char *key, const IoTAPSParam &param)
#define IOTAPS_CONNECTED()                                                                    \
  static void iotaps_connected_handler();                                                     \
  static IoTAPSEventRegistrar iotaps_connected_registrar(IoTAPSEventRegistrar::Connected,     \
                                                         iotaps_connected_handler);           \
  static void iotaps_connected_handler()
#define IOTAPS_DISCONNECTED()                                                                 \
  static void iotaps_disconnected_handler();                                                  \
  static IoTAPSEventRegistrar iotaps_disconnected_registrar(IoTAPSEventRegistrar::Disconnected, \
                                                            iotaps_disconnected_handler);     \
  static void iotaps_disconnected_handler()

// Runs functions every so often from loop(), without delay().
class IoTAPSTimer {
 public:
  typedef void (*Callback)();
  static const int MAX_TIMERS = IOTAPS_MAX_TIMERS;
  int setInterval(unsigned long ms, Callback callback) { return add(ms, callback, 0); }
  int setTimeout(unsigned long ms, Callback callback) { return add(ms, callback, 1); }
  int setTimer(unsigned long ms, Callback callback, unsigned int times) { return times ? add(ms, callback, times) : -1; }
  void deleteTimer(int id) {
    if (id >= 0 && id < MAX_TIMERS) slots_[id].callback = nullptr;
  }
  void restartTimer(int id) {
    if (id >= 0 && id < MAX_TIMERS) slots_[id].last = millis();
  }
  void enable(int id) {
    if (id >= 0 && id < MAX_TIMERS) slots_[id].enabled = true;
  }
  void disable(int id) {
    if (id >= 0 && id < MAX_TIMERS) slots_[id].enabled = false;
  }
  bool isEnabled(int id) const { return id >= 0 && id < MAX_TIMERS && slots_[id].callback && slots_[id].enabled; }
  int getNumTimers() const {
    int n = 0;
    for (int i = 0; i < MAX_TIMERS; i++) n += slots_[i].callback != nullptr;
    return n;
  }
  void run() {
    unsigned long now = millis();
    for (int i = 0; i < MAX_TIMERS; i++) {
      Slot &s = slots_[i];
      if (!s.callback || !s.enabled || now - s.last < s.interval) continue;
      s.last = now;
      Callback callback = s.callback;
      if (s.remaining > 0 && --s.remaining == 0) s.callback = nullptr;
      callback();
    }
  }

 private:
  struct Slot {
    Callback callback = nullptr;
    unsigned long interval = 0, last = 0;
    unsigned int remaining = 0;
    bool enabled = false;
  };
  int add(unsigned long ms, Callback callback, unsigned int times) {
    for (int i = 0; i < MAX_TIMERS; i++) {
      if (slots_[i].callback) continue;
      slots_[i].callback = callback;
      slots_[i].interval = ms;
      slots_[i].last = millis();
      slots_[i].remaining = times;
      slots_[i].enabled = true;
      return i;
    }
    return -1;
  }
  Slot slots_[MAX_TIMERS];
};

class IoTAPSLinkClass;

// The Terminal widget: lines printed here go out as one text value each.
class IoTAPSLinkTerminal : public Print {
 public:
  void attach(IoTAPSVirtualPin pin) { snprintf(key_, sizeof(key_), "V%d", (int)pin); }
  void attach(const char *key) { strncpy(key_, key, sizeof(key_) - 1); }
  size_t write(uint8_t c) override;
  using Print::write;

 private:
  char key_[25] = {0};
  char line_[IOTAPS_LINK_MAX_TEXT + 1] = {0};
  uint8_t length_ = 0;
};

class IoTAPSLinkClass {
 public:
  // The logo goes to the same line; the gateway ignores what is not a frame.
  void begin(Stream &port, const char *firmware = IOTAPS_LINK_FIRMWARE, bool showLogo = true) {
    port_ = &port;
    firmware_ = firmware;
    if (showLogo) {
      iotaps::printLogo(port);
      port.println(IOTAPS_FLASH("  IoTAPS Library v" IOTAPS_VERSION " | link to the IoTAPS gateway"));
    }
    sendHello();
  }
  // A Tier 1 sketch, unchanged: the link runs on Serial (begin it in setup()).
  void begin(const char *, const char *, const IoTAPSConfig &config) {
    begin(Serial, config.firmware, config.log && config.showLogo);
  }
  // Waits like delay() and keeps the link to the gateway alive meanwhile (1.0.2). On a link board
  // the command handlers may run inside it, as they do from run().
  void delay(unsigned long ms) {
    unsigned long start = millis();
    while (millis() - start < ms) {
      run();
      ::delay(1);
    }
  }

  void run() {
    if (port_ == nullptr) return;
    while (port_->available() > 0) {
      if (reader_.feed((char)port_->read())) handle(reader_.body());
    }
    unsigned long now = millis();
    if (now - pingAt_ >= iotaps::link::PING_EVERY_MS || pingAt_ == 0) {
      pingAt_ = now | 1;
      frame('P');
      end();
    }
    if (linked_ && now - answerAt_ >= iotaps::link::SILENT_AFTER_MS) setLinked(false);  // the gateway is gone
    // The board's own health, every minute: the gateway passes it on beside its own.
    if (now - statsAt_ >= 60000UL || statsAt_ == 0) {
      statsAt_ = now | 1;
      virtualWrite("board_uptime_s", (long)(now / 1000UL));
#if defined(__AVR__)
      virtualWrite("board_free_ram_bytes", (long)freeRam());
#endif
    }
  }
  bool connected() const { return linked_; }
  // Nothing waits here: the board only writes short frames to its serial port.
  bool backgroundNetwork() const { return false; }
  String deviceName() const { return String(); }  // known to the gateway only
  String deviceId() const { return String(); }

  void virtualWrite(IoTAPSVirtualPin pin, int v) { virtualWrite(pinKey(pin), (long)v); }
  void virtualWrite(IoTAPSVirtualPin pin, unsigned int v) { virtualWrite(pinKey(pin), (long)v); }
  void virtualWrite(IoTAPSVirtualPin pin, long v) { virtualWrite(pinKey(pin), v); }
  void virtualWrite(IoTAPSVirtualPin pin, unsigned long v) { virtualWrite(pinKey(pin), v); }
  void virtualWrite(IoTAPSVirtualPin pin, bool v) { virtualWrite(pinKey(pin), v); }
  void virtualWrite(IoTAPSVirtualPin pin, double v) { virtualWrite(pinKey(pin), v); }
  void virtualWrite(IoTAPSVirtualPin pin, float v) { virtualWrite(pinKey(pin), (double)v); }
  void virtualWrite(IoTAPSVirtualPin pin, const char *v) { virtualWrite(pinKey(pin), v); }
  void virtualWrite(IoTAPSVirtualPin pin, const String &v) { virtualWrite(pinKey(pin), v.c_str()); }
  void virtualWrite(const char *key, int v) { virtualWrite(key, (long)v); }
  void virtualWrite(const char *key, unsigned int v) { virtualWrite(key, (long)v); }
  void virtualWrite(const char *key, long v) {
    char text[12];
    snprintf(text, sizeof(text), "%ld", v);
    value(key, 'i', text);
  }
  void virtualWrite(const char *key, unsigned long v) {
    char text[12];
    snprintf(text, sizeof(text), "%lu", v);
    value(key, 'i', text);
  }
  void virtualWrite(const char *key, bool v) { value(key, 'b', v ? "1" : "0"); }
  void virtualWrite(const char *key, float v) { virtualWrite(key, (double)v); }
  void virtualWrite(const char *key, double v) {
    if (isnan(v) || isinf(v)) return;
    char text[20];
    formatDecimal(v, text);
    value(key, 'd', text);
  }
  void virtualWrite(const char *key, const char *v) { value(key, 's', v); }
  void virtualWrite(const char *key, const String &v) { value(key, 's', v.c_str()); }
  void setAttribute(const char *name, const char *text) {
    frame('A');
    w().raw(' ');
    w().text(name);
    w().raw(' ');
    w().text(text, 256);
    end();
  }
  void setAttribute(const char *name, const String &text) { setAttribute(name, text.c_str()); }

  void onWrite(IoTAPSVirtualPin pin, IoTAPSWriteHandler handler) { onWrite(pinKey(pin), handler); }
  void onWrite(const char *key, IoTAPSWriteHandler handler) {
    for (uint8_t i = 0; i < IOTAPS_LINK_HANDLERS; i++) {
      if (handlers_[i].handler == nullptr) {
        strncpy(handlers_[i].key, key, sizeof(handlers_[i].key) - 1);
        handlers_[i].handler = handler;
        return;
      }
    }
  }
  void syncVirtual(IoTAPSVirtualPin pin) { syncVirtual(pinKey(pin)); }
  void syncVirtual(const char *key) {
    frame('S');
    w().raw(' ');
    w().text(key);
    end();
  }
  void restart() {
#if defined(__AVR__)
    wdt_enable(WDTO_15MS);
    for (;;) {
    }
#endif
  }

  IoTAPSLinkTerminal terminal;

 private:
  struct Handler {
    char key[25] = {0};
    IoTAPSWriteHandler handler = nullptr;
  };
  struct Put {
    Stream *port;
    void operator()(char c) const { port->write((uint8_t)c); }
  };
  typedef iotaps::link::LineWriter<Put> Writer;

  const char *pinKey(IoTAPSVirtualPin pin) {
    snprintf(pinKey_, sizeof(pinKey_), "V%d", (int)pin);
    return pinKey_;
  }
  static void formatDecimal(double v, char *out) {
#if defined(__AVR__)
    dtostrf(v, 1, 4, out);
    // 21.5000 -> 21.5
    char *dot = strchr(out, '.');
    if (dot) {
      char *end = out + strlen(out) - 1;
      while (end > dot && *end == '0') *end-- = '\0';
      if (end == dot) *end = '\0';
    }
#else
    snprintf(out, 20, "%.6g", v);
#endif
  }
  Writer &w() { return writer_; }
  void frame(char type) {
    writer_ = Writer(Put{port_});
    writer_.raw(type);
  }
  void end() { writer_.end(); }
  void value(const char *key, char type, const char *text) {
    if (port_ == nullptr) return;
    frame('W');
    w().raw(' ');
    w().text(key);
    w().raw(' ');
    w().raw(type);
    w().text(text, IOTAPS_LINK_MAX_TEXT * 4);
    end();
  }
  void sendHello() {
    frame('H');
    w().raw(' ');
    w().text(firmware_);
    end();
  }
  void setLinked(bool linked) {
    if (linked == linked_) return;
    linked_ = linked;
    for (IoTAPSEventRegistrar *e = IoTAPSEventRegistrar::head; e; e = e->next) {
      if (e->event == (linked ? IoTAPSEventRegistrar::Connected : IoTAPSEventRegistrar::Disconnected)) e->handler();
    }
  }
  // "K 1", "C key bvalue"
  void handle(char *body) {
    if (body[0] == 'K' && body[1] == ' ') {
      answerAt_ = millis();
      setLinked(body[2] == '1');
      return;
    }
    if (body[0] == 'R') {  // the gateway started: say hello again
      sendHello();
      return;
    }
    if (body[0] != 'C' || body[1] != ' ') return;
    char *key = body + 2;
    char *space = strchr(key, ' ');
    if (space == nullptr || space[1] == '\0') return;
    *space = '\0';
    char kind = space[1];
    IoTAPSParam param(space + 2, kind == 'b' ? IoTAPSParam::Boolean : kind == 'n' ? IoTAPSParam::Number : IoTAPSParam::Text);
    bool handled = false;
    for (IoTAPSWriteRegistrar *r = IoTAPSWriteRegistrar::head; r; r = r->next) {
      if (strcmp(r->key, key) == 0) {
        r->handler(param);
        handled = true;
      }
    }
    for (uint8_t i = 0; i < IOTAPS_LINK_HANDLERS; i++) {
      if (handlers_[i].handler && strcmp(handlers_[i].key, key) == 0) {
        handlers_[i].handler(param);
        handled = true;
      }
    }
    if (!handled && IoTAPSDefaultRegistrar::handler) IoTAPSDefaultRegistrar::handler(key, param);
    frame('k');
    w().raw(' ');
    w().text(key);
    end();
  }

  Stream *port_ = nullptr;
  const char *firmware_ = "";
  iotaps::link::LineReader<IOTAPS_LINK_MAX_TEXT + 40> reader_;
  Writer writer_{Put{nullptr}};
  unsigned long pingAt_ = 0, answerAt_ = 0, statsAt_ = 0;
#if defined(__AVR__)
  // Between the heap and the stack.
  static int freeRam() {
    extern int __heap_start, *__brkval;
    int here;
    return (int)&here - (__brkval == 0 ? (int)&__heap_start : (int)__brkval);
  }
#endif
  bool linked_ = false;
  char pinKey_[5];
  Handler handlers_[IOTAPS_LINK_HANDLERS];
};

// One instance per program (weak: any file may include the header).
__attribute__((weak)) IoTAPSLinkClass IoTAPS;
extern IoTAPSLinkClass IoTAPS;

inline size_t IoTAPSLinkTerminal::write(uint8_t c) {
  if (c == '\r') return 1;
  if (c == '\n' || length_ >= IOTAPS_LINK_MAX_TEXT) {
    line_[length_] = '\0';
    if (key_[0] != '\0' && length_ > 0) IoTAPS.virtualWrite(key_, (const char *)line_);
    length_ = 0;
    if (c == '\n') return 1;
  }
  line_[length_++] = (char)c;
  return 1;
}
