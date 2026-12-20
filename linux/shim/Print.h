#pragma once

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "WString.h"

class Print;

class Printable {
 public:
  virtual ~Printable() {}
  virtual size_t printTo(Print &p) const = 0;
};

class Print {
 public:
  virtual ~Print() {}
  virtual size_t write(uint8_t c) = 0;
  virtual size_t write(const uint8_t *buffer, size_t size) {
    size_t n = 0;
    while (size--) n += write(*buffer++);
    return n;
  }
  size_t write(const char *text) { return text == nullptr ? 0 : write((const uint8_t *)text, strlen(text)); }
  size_t write(const char *buffer, size_t size) { return write((const uint8_t *)buffer, size); }
  virtual void flush() {}

  size_t print(const char *text) { return write(text); }
  size_t print(const String &text) { return write((const uint8_t *)text.c_str(), text.length()); }
  size_t print(char c) { return write((uint8_t)c); }
  size_t print(int value) { return printf("%d", value); }
  size_t print(unsigned int value) { return printf("%u", value); }
  size_t print(long value) { return printf("%ld", value); }
  size_t print(unsigned long value) { return printf("%lu", value); }
  size_t print(double value, int digits = 2) { return printf("%.*f", digits, value); }
  size_t println() { return write("\r\n"); }
  template <typename T>
  size_t println(const T &value) {
    size_t n = print(value);
    return n + println();
  }
  size_t printf(const char *format, ...) __attribute__((format(printf, 2, 3))) {
    char buffer[512];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    if (n < 0) return 0;
    return write((const uint8_t *)buffer, (size_t)n < sizeof(buffer) ? (size_t)n : sizeof(buffer) - 1);
  }
};
