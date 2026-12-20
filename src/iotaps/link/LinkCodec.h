// IoTAPS link protocol 1: a small board (Arduino Uno, Nano, Mega) and the IoTAPS gateway over
// a serial line. One frame per line, readable in a serial monitor:
//
//   <body>*<crc>\n      crc: CRC-8 (polynomial 0x07) of <body>, two uppercase hex digits
//
// Board -> gateway                       Gateway -> board
//   H <firmware>    hello (at start)       C <key> <kind><value>  a command (kind b, n, s)
//   W <key> <type><value>  a value         K <0|1>  answer to a ping: 1 while IoTAPS is reached
//     (type b bool, i integer, d decimal, s text)
//   A <name> <text>  an attribute
//   P               ping, every 5 s
//   k <key>         a command was handled (the gateway stops repeating it)
//   S <key>         repeat the last command of <key>
//
// Texts escape backslash, CR and LF (\\, \r, \n); the last '*' of a line starts the CRC.
// Header-only and free of the standard library, so the AVR side stays small.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace iotaps {
namespace link {

const uint8_t PROTOCOL = 1;
const unsigned long PING_EVERY_MS = 5000;
const unsigned long SILENT_AFTER_MS = 15000;  // three pings missed: the other side is gone
const unsigned long RESEND_MS = 1000;          // an unanswered command is sent again
const uint8_t RESEND_TIMES = 5;

inline uint8_t crc8(uint8_t crc, uint8_t byte) {
  crc ^= byte;
  for (uint8_t bit = 0; bit < 8; bit++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
  return crc;
}

inline char hexDigit(uint8_t v) { return (char)(v < 10 ? '0' + v : 'A' + v - 10); }

inline int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

// Collects bytes into a line and checks it. `Size` is the longest line kept (longer lines are
// dropped whole).
template <size_t Size>
class LineReader {
 public:
  // True when a complete line with a correct CRC is in body() (NUL-terminated, unescaped).
  bool feed(char c) {
    if (c == '\r') return false;
    if (c != '\n') {
      if (length_ < Size - 1) {
        line_[length_++] = c;
      } else {
        overflow_ = true;
      }
      return false;
    }
    bool ok = !overflow_ && check();
    length_ = 0;
    overflow_ = false;
    return ok;
  }
  char *body() { return line_; }
  size_t bodyLength() const { return bodyLength_; }

 private:
  bool check() {
    int star = -1;
    for (size_t i = 0; i < length_; i++) {
      if (line_[i] == '*') star = (int)i;
    }
    if (star < 0 || (size_t)star + 3 != length_) return false;
    int high = hexValue(line_[star + 1]), low = hexValue(line_[star + 2]);
    if (high < 0 || low < 0) return false;
    uint8_t crc = 0;
    for (int i = 0; i < star; i++) crc = crc8(crc, (uint8_t)line_[i]);
    if (crc != (uint8_t)(high * 16 + low)) return false;
    // Unescape in place.
    size_t out = 0;
    for (int i = 0; i < star; i++) {
      char c = line_[i];
      if (c == '\\' && i + 1 < star) {
        char n = line_[++i];
        c = n == 'n' ? '\n' : n == 'r' ? '\r' : n;
      }
      line_[out++] = c;
    }
    line_[out] = '\0';
    bodyLength_ = out;
    return true;
  }
  char line_[Size];
  size_t length_ = 0;
  size_t bodyLength_ = 0;
  bool overflow_ = false;
};

// Writes one frame through `put(c)` (any callable taking a char), computing the CRC on the way.
template <typename Put>
class LineWriter {
 public:
  explicit LineWriter(Put put) : put_(put) {}
  void raw(char c) {
    crc_ = crc8(crc_, (uint8_t)c);
    put_(c);
  }
  void raw(const char *text) {
    while (*text) raw(*text++);
  }
  // A text with backslash, CR and LF escaped.
  void text(const char *value, size_t limit = (size_t)-1) {
    for (size_t i = 0; value[i] != '\0' && i < limit; i++) {
      char c = value[i];
      if (c == '\\') {
        raw('\\');
        raw('\\');
      } else if (c == '\n') {
        raw('\\');
        raw('n');
      } else if (c == '\r') {
        raw('\\');
        raw('r');
      } else {
        raw(c);
      }
    }
  }
  void end() {
    uint8_t crc = crc_;
    put_('*');
    put_(hexDigit(crc >> 4));
    put_(hexDigit(crc & 0x0F));
    put_('\n');
    crc_ = 0;
  }

 private:
  Put put_;
  uint8_t crc_ = 0;
};

}  // namespace link
}  // namespace iotaps
