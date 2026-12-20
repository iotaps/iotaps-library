// Command values, the Time input, the terminal, timers and the handler registrations.
#define IOTAPS_LIBRARY_SOURCE  // IoTAPS.h: this is the library, not a sketch
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include "../IoTAPS.h"
#include "Protocol.h"

#include <ctype.h>
#include <errno.h>
#include <climits>
#include <stdlib.h>

IoTAPSWriteRegistrar *IoTAPSWriteRegistrar::head = nullptr;
IoTAPSEventRegistrar *IoTAPSEventRegistrar::head = nullptr;
void (*IoTAPSDefaultRegistrar::handler)(const char *, const IoTAPSParam &) = nullptr;

IoTAPSWriteRegistrar::IoTAPSWriteRegistrar(const char *key, void (*handler)(const IoTAPSParam &))
    : key(key), handler(handler), next(head) {
  head = this;
}

IoTAPSEventRegistrar::IoTAPSEventRegistrar(Event event, void (*handler)()) : event(event), handler(handler), next(head) {
  head = this;
}

IoTAPSDefaultRegistrar::IoTAPSDefaultRegistrar(void (*h)(const char *, const IoTAPSParam &)) { handler = h; }

// -- IoTAPSParam ----------------------------------------------------------------------------

// Whole numbers are read as whole numbers (exact beyond 2^24, unlike a float); a decimal or an
// exponent goes through double and is cut towards zero.
long long IoTAPSParam::asLongLong() const {
  const char *text = text_.c_str();
  if (text_ == "true") return 1;
  if (text_ == "false") return 0;
  bool decimal = false;
  for (const char *p = text; *p != '\0'; p++) {
    if (*p == '.' || *p == 'e' || *p == 'E') decimal = true;
  }
  if (decimal) {
    double value = atof(text);
    if (value >= 9.2e18) return LLONG_MAX;
    if (value <= -9.2e18) return LLONG_MIN;
    return (long long)value;
  }
  errno = 0;
  long long value = strtoll(text, nullptr, 10);
  return value;  // strtoll saturates at LLONG_MIN/LLONG_MAX
}

long IoTAPSParam::asLong() const {
  long long value = asLongLong();
  if (value > LONG_MAX) return LONG_MAX;
  if (value < LONG_MIN) return LONG_MIN;
  return (long)value;
}

int IoTAPSParam::asInt() const {
  long long value = asLongLong();
  if (value > INT_MAX) return INT_MAX;
  if (value < INT_MIN) return INT_MIN;
  return (int)value;
}

double IoTAPSParam::asDouble() const {
  if (text_ == "true") return 1;
  if (text_ == "false") return 0;
  return atof(text_.c_str());
}

size_t IoTAPSParam::count() const {
  if (text_.length() == 0) return 0;
  size_t fields = 1;
  for (size_t i = 0; i < text_.length(); i++) {
    if (text_[i] == ',') fields++;
  }
  return fields;
}

IoTAPSParam IoTAPSParam::operator[](size_t index) const {
  int start = 0;
  for (size_t field = 0; field < index; field++) {
    int comma = text_.indexOf(',', start);
    if (comma < 0) return IoTAPSParam(String());
    start = comma + 1;
  }
  int end = text_.indexOf(',', start);
  String part = end < 0 ? text_.substring(start) : text_.substring(start, end);
  part.trim();
  return IoTAPSParam(part);
}

// -- TimeInputParam -------------------------------------------------------------------------

static int clockMinutes(const String &text) {
  if (text.length() != 5 || text[2] != ':' || !isdigit((unsigned char)text[0]) || !isdigit((unsigned char)text[1]) ||
      !isdigit((unsigned char)text[3]) || !isdigit((unsigned char)text[4])) {
    return -1;
  }
  int hour = text.substring(0, 2).toInt();
  int minute = text.substring(3, 5).toInt();
  return hour < 24 && minute < 60 ? hour * 60 + minute : -1;
}

TimeInputParam::TimeInputParam(const IoTAPSParam &param) {
  String text = param.asStr();
  bool start = false;
  int from = 0;
  while (from <= (int)text.length()) {
    int end = text.indexOf(';', from);
    if (end < 0) end = text.length();
    String part = text.substring(from, end);
    int at = part.indexOf('=');
    if (at > 0) {
      String name = part.substring(0, at);
      String value = part.substring(at + 1);
      name.trim();
      value.trim();
      if (name == "start") {
        startMinute_ = clockMinutes(value);
        start = startMinute_ >= 0;
      } else if (name == "stop") {
        stopMinute_ = clockMinutes(value);
      } else if (name == "days") {
        days_ = 0;
        for (size_t i = 0; i < value.length(); i++) {
          if (value[i] >= '1' && value[i] <= '7') days_ |= (uint8_t)(1 << (value[i] - '0'));
        }
      } else if (name == "tz" && value.length() > 0) {
        tz_ = value;
      }
    }
    from = end + 1;
  }
  valid_ = start;
}

TimeInputParam IoTAPSParam::asTimeInput() const { return TimeInputParam(*this); }
// -- Several values as one (Library v1) -------------------------------------------------------

// Numbers as the envelope writes them (ArduinoJson: whole numbers exact, decimals shortest).
void IoTAPSValue::appendTo(String &out) const {
  if (kind_ == Text) {
    out += text_;
    return;
  }
  if (kind_ == Boolean) {
    out += integer_ != 0 ? '1' : '0';
    return;
  }
  JsonDocument doc;
  JsonObject object = doc.to<JsonObject>();
  if (kind_ == Integer) {
    iotaps::protocol::putInteger(object, "v", integer_);
  } else {
    iotaps::protocol::putDecimal(object, "v", decimal_);
  }
  String text;
  serializeJson(object["v"], text);
  out += text;
}

String IoTAPSClass::join(std::initializer_list<IoTAPSValue> values) {
  String out;
  bool first = true;
  for (const IoTAPSValue &value : values) {
    if (!first) out += ',';
    value.appendTo(out);
    first = false;
  }
  return out;
}

// -- IoTAPSTerminal -------------------------------------------------------------------------
void IoTAPSTerminal::attach(IoTAPSVirtualPin pin) { key_ = String("V") + String((int)pin); }

void IoTAPSTerminal::attach(const char *key) { key_ = key; }

size_t IoTAPSTerminal::write(uint8_t c) {
  if (c == '\r') return 1;
  if (c == '\n') {
    if (pending_.length() > 0) pending_ += '\n';
    pending_ += line_;
    line_ = "";
    // Keep the newest lines when more than a value's worth piles up.
    if (pending_.length() > IOTAPS_MAX_TEXT) {
      int cut = pending_.indexOf('\n', pending_.length() - IOTAPS_MAX_TEXT);
      pending_ = cut < 0 ? pending_.substring(pending_.length() - IOTAPS_MAX_TEXT) : pending_.substring(cut + 1);
    }
    return 1;
  }
  if (line_.length() < IOTAPS_MAX_TEXT) line_ += (char)c;
  return 1;
}

size_t IoTAPSTerminal::write(const uint8_t *buffer, size_t size) {
  for (size_t i = 0; i < size; i++) write(buffer[i]);
  return size;
}

void IoTAPSTerminal::flush() {
  if (line_.length() > 0) write((uint8_t)'\n');
}

bool IoTAPSTerminal::take(String &key, String &text) {
  if (key_.length() == 0 || pending_.length() == 0) return false;
  key = key_;
  text = pending_;
  pending_ = "";
  return true;
}

// -- IoTAPSTimer ----------------------------------------------------------------------------

int IoTAPSTimer::add(unsigned long ms, Callback callback, unsigned int times) {
  for (int i = 0; i < MAX_TIMERS; i++) {
    if (slots_[i].used) continue;
    slots_[i].callback = callback;
    slots_[i].interval = ms;
    slots_[i].last = millis();
    slots_[i].remaining = times;
    slots_[i].used = true;
    slots_[i].enabled = true;
    return i;
  }
  return -1;
}

int IoTAPSTimer::setInterval(unsigned long ms, Callback callback) { return add(ms, callback, 0); }

int IoTAPSTimer::setTimeout(unsigned long ms, Callback callback) { return add(ms, callback, 1); }

int IoTAPSTimer::setTimer(unsigned long ms, Callback callback, unsigned int times) {
  return times == 0 ? -1 : add(ms, callback, times);
}

void IoTAPSTimer::deleteTimer(int id) {
  if (id < 0 || id >= MAX_TIMERS) return;
  slots_[id] = Slot();
}

void IoTAPSTimer::restartTimer(int id) {
  if (id >= 0 && id < MAX_TIMERS && slots_[id].used) slots_[id].last = millis();
}

void IoTAPSTimer::enable(int id) {
  if (id >= 0 && id < MAX_TIMERS && slots_[id].used) slots_[id].enabled = true;
}

void IoTAPSTimer::disable(int id) {
  if (id >= 0 && id < MAX_TIMERS) slots_[id].enabled = false;
}

bool IoTAPSTimer::isEnabled(int id) const { return id >= 0 && id < MAX_TIMERS && slots_[id].used && slots_[id].enabled; }

bool IoTAPSTimer::changeInterval(int id, unsigned long ms) {
  if (id < 0 || id >= MAX_TIMERS || !slots_[id].used) return false;
  slots_[id].interval = ms;
  slots_[id].last = millis();
  return true;
}

long IoTAPSTimer::remainingTime(int id) const {
  if (id < 0 || id >= MAX_TIMERS || !slots_[id].used) return -1;
  unsigned long gone = millis() - slots_[id].last;
  return gone >= slots_[id].interval ? 0 : (long)(slots_[id].interval - gone);
}

void IoTAPSTimer::executeNow(int id) {
  if (id < 0 || id >= MAX_TIMERS || !slots_[id].used) return;
  Slot &slot = slots_[id];
  slot.last = millis();
  Callback callback = slot.callback;
  if (slot.remaining > 0 && --slot.remaining == 0) slot = Slot();
  if (callback) callback();
}

void IoTAPSTimer::toggle(int id) {
  if (id >= 0 && id < MAX_TIMERS && slots_[id].used) slots_[id].enabled = !slots_[id].enabled;
}

void IoTAPSTimer::enableAll() {
  for (int i = 0; i < MAX_TIMERS; i++) {
    if (slots_[i].used) slots_[i].enabled = true;
  }
}

void IoTAPSTimer::disableAll() {
  for (int i = 0; i < MAX_TIMERS; i++) slots_[i].enabled = false;
}

int IoTAPSTimer::getNumTimers() const {
  int used = 0;
  for (int i = 0; i < MAX_TIMERS; i++) used += slots_[i].used ? 1 : 0;
  return used;
}

void IoTAPSTimer::run() {
  unsigned long now = millis();
  for (int i = 0; i < MAX_TIMERS; i++) {
    Slot &slot = slots_[i];
    if (!slot.used || !slot.enabled || now - slot.last < slot.interval) continue;
    // Late runs are not made up: the next one is an interval after this one.
    slot.last = now;
    Callback callback = slot.callback;
    if (slot.remaining > 0 && --slot.remaining == 0) slot = Slot();
    if (callback) callback();
  }
}
#endif
