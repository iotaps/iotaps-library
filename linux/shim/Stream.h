#pragma once

#include "Print.h"

unsigned long millis();

class Stream : public Print {
 public:
  virtual int available() = 0;
  virtual int read() = 0;
  virtual int peek() = 0;
  void setTimeout(unsigned long ms) { timeout_ = ms; }
  unsigned long getTimeout() const { return timeout_; }
  size_t readBytes(char *buffer, size_t length) {
    size_t count = 0;
    unsigned long started = millis();
    while (count < length) {
      int c = read();
      if (c < 0) {
        if (millis() - started >= timeout_) break;
        continue;
      }
      buffer[count++] = (char)c;
      started = millis();
    }
    return count;
  }
  size_t readBytes(uint8_t *buffer, size_t length) { return readBytes((char *)buffer, length); }
  String readStringUntil(char terminator) {
    String out;
    char c;
    while (readBytes(&c, 1) == 1 && c != terminator) out += c;
    return out;
  }

 protected:
  unsigned long timeout_ = 1000;
};
