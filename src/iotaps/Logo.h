// The IoTAPS logo on the serial port when the library starts (IoTAPSConfig::showLogo, or
// #define IOTAPS_NO_LOGO before #include <IoTAPS.h> to leave it out of the firmware).
// Kept in flash (F()) on boards that separate it from RAM.
#pragma once

#include <Arduino.h>

#if defined(IOTAPS_LINUX) || !defined(F)
#define IOTAPS_FLASH(text) (text)
#else
#define IOTAPS_FLASH(text) F(text)
#endif

namespace iotaps {

inline void printLogo(Print &out) {
#if !defined(IOTAPS_NO_LOGO)
  out.println();
  out.println(IOTAPS_FLASH(R"=====(    ____    _________    ____  _____
   /  _/___/_  __/   |  / __ \/ ___/
   / // __ \/ / / /| | / /_/ /\__ \
 _/ // /_/ / / / ___ |/ ____/___/ /
/___/\____/_/ /_/  |_/_/    /____/)====="));
#else
  (void)out;
#endif
}

}  // namespace iotaps
