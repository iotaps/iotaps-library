// The Linux side of the Arduino API (see Arduino.h).
#include "Arduino.h"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <chrono>
#include <thread>

namespace iotaps_host {
unsigned long realMillis() {
  using namespace std::chrono;
  static const steady_clock::time_point start = steady_clock::now();
  return (unsigned long)duration_cast<milliseconds>(steady_clock::now() - start).count();
}
static void realSleep(unsigned long ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
unsigned long (*clock)() = realMillis;
void (*sleeper)(unsigned long) = realSleep;
void (*pinWriter)(uint8_t, uint8_t) = nullptr;
int (*pinReader)(uint8_t) = nullptr;
void (*pinAnalogWriter)(uint8_t, int) = nullptr;
}  // namespace iotaps_host

unsigned long millis() { return iotaps_host::clock(); }
unsigned long micros() { return millis() * 1000UL; }
void delay(unsigned long ms) { iotaps_host::sleeper(ms); }

HostSerial Serial;

size_t HostSerial::write(uint8_t c) { return write(&c, 1); }

size_t HostSerial::write(const uint8_t *buffer, size_t size) {
  if (capture) output.concat(String((const char *)buffer, size));
  if (!quiet) fwrite(buffer, 1, size, stdout);
  return size;
}

static bool stdinReady() {
  struct pollfd fd = {0, POLLIN, 0};
  return poll(&fd, 1, 0) > 0 && (fd.revents & POLLIN);
}

int HostSerial::available() {
  if (capture) return (int)input.length();
  return stdinReady() ? 1 : 0;
}

int HostSerial::read() {
  if (capture) {
    if (input.length() == 0) return -1;
    char c = input[0];
    input.remove(0, 1);
    return (unsigned char)c;
  }
  if (!stdinReady()) return -1;
  unsigned char c;
  return ::read(0, &c, 1) == 1 ? c : -1;
}

int HostSerial::peek() { return capture && input.length() > 0 ? (unsigned char)input[0] : -1; }
