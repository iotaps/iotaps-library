// The Arduino API IoTAPS needs, for Linux (Raspberry Pi, the gateway) and the host tests.
// Time can be driven by a test: set iotaps_host::clock to a function of your own.
#pragma once

#ifndef ARDUINO
#define ARDUINO 10819
#endif
#ifndef ARDUINOJSON_ENABLE_PROGMEM
#define ARDUINOJSON_ENABLE_PROGMEM 0
#endif

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <functional>

#include "WString.h"

namespace iotaps_host {
// The milliseconds clock; delay() calls `sleeper` (real sleep by default).
extern unsigned long (*clock)();
extern void (*sleeper)(unsigned long ms);
extern void (*pinWriter)(uint8_t pin, uint8_t value);
extern int (*pinReader)(uint8_t pin);  // nullptr: every pin reads LOW
extern void (*pinAnalogWriter)(uint8_t pin, int value);
unsigned long realMillis();
}  // namespace iotaps_host

unsigned long millis();
unsigned long micros();
void delay(unsigned long ms);
inline void delayMicroseconds(unsigned int) {}
inline void yield() {}
inline long random(long howBig) { return howBig > 0 ? ::random() % howBig : 0; }
inline long random(long low, long high) { return high > low ? low + ::random() % (high - low) : low; }

#define HIGH 1
#define LOW 0
#define INPUT 0
#define OUTPUT 1
#define INPUT_PULLUP 2
inline void pinMode(uint8_t, uint8_t) {}
inline void digitalWrite(uint8_t pin, uint8_t value) {
  if (iotaps_host::pinWriter != nullptr) iotaps_host::pinWriter(pin, value);
}
inline int digitalRead(uint8_t pin) { return iotaps_host::pinReader != nullptr ? iotaps_host::pinReader(pin) : LOW; }
inline void analogWrite(uint8_t pin, int value) {
  if (iotaps_host::pinAnalogWriter != nullptr) iotaps_host::pinAnalogWriter(pin, value);
}

#ifndef constrain
template <typename T, typename L, typename H>
inline T constrain(T value, L low, H high) {
  return value < (T)low ? (T)low : value > (T)high ? (T)high : value;
}
#endif

// Text kept in flash on the boards (the setup page, 1.0.2) is ordinary memory here.
#ifndef PROGMEM
#define PROGMEM
#endif
inline void *memcpy_P(void *dest, const void *src, size_t length) { return memcpy(dest, src, length); }
#include "Print.h"
#include "Stream.h"
#include "IPAddress.h"
#include "Client.h"

// Serial: stdout for output, stdin (non-blocking) for input.
class HostSerial : public Stream {
 public:
  void begin(unsigned long) {}
  void end() {}
  size_t write(uint8_t c) override;
  size_t write(const uint8_t *buffer, size_t size) override;
  int available() override;
  int read() override;
  int peek() override;
  void flush() override { fflush(stdout); }
  operator bool() const { return true; }
  // Tests feed input and capture output.
  String input;
  String output;
  bool capture = false;
  bool quiet = false;
};
extern HostSerial Serial;
