#pragma once

#include <stdint.h>

#include "WString.h"

class IPAddress {
 public:
  IPAddress() {}
  IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) : bytes_{a, b, c, d} {}
  uint8_t operator[](int index) const { return bytes_[index]; }
  String toString() const {
    char text[16];
    snprintf(text, sizeof(text), "%u.%u.%u.%u", bytes_[0], bytes_[1], bytes_[2], bytes_[3]);
    return String(text);
  }

 private:
  uint8_t bytes_[4] = {0, 0, 0, 0};
};
