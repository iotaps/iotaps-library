// The status LED and the setup button of known boards (IoTAPS Library v1). Read in the sketch's
// file (IoTAPS.h): a sketch picks a board with #define IOTAPS_BOARD_<NAME> above the include;
// without one, the board chosen in the IDE (its core's ARDUINO_<board> macro) picks the row;
// without a row, LED_BUILTIN and no button. config.statusLed = false and config.setupButton = -1
// turn them off.
//
// Each row: the preset, the IDE's board macro, the board in IoTAPS's catalog
// (backend/src/iotaps/catalog: led, led_kind, button; backend/tests/unit/test_board_presets.py
// keeps the two in step), then IOTAPS_PRESET(led GPIO or -1, kind, button GPIO or -1). Kinds:
// HIGH (a plain LED, on at HIGH), LOW (on at LOW), RGB (an addressable RGB LED, ESP32 only, driven
// with the core's rgbLedWrite).
#pragma once

#define IOTAPS_LED_HIGH 0
#define IOTAPS_LED_LOW 1
#define IOTAPS_LED_RGB 2      // addressable (WS2812) on an ESP32
#define IOTAPS_LED_RGB_PWM 3  // three PWM pins (config.statusLedRgb)
#define IOTAPS_PIN_BOARD -2   // the board's, from this table
#define IOTAPS_PRESET(led, kind, button) led, IOTAPS_LED_##kind, button
// clang-format off
// 1. A preset the sketch defined.
#if defined(IOTAPS_BOARD_ESP32_DEVKIT)  // catalog: esp32-dev-module
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(2, HIGH, 0)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_DOIT_DEVKIT_V1)  // catalog: doit-devkit-v1
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(2, HIGH, 0)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_NODEMCU_32S)  // catalog: nodemcu-32s
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(2, HIGH, 0)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_LOLIN_D32)  // catalog: lolin-d32
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(5, LOW, -1)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_HUZZAH32)  // catalog: huzzah32
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(13, HIGH, -1)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_ESP32S2_SAOLA)  // catalog: esp32-s2-saola-1
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(18, RGB, 0)
#define IOTAPS_BOARD_RANK 2
#define IOTAPS_BOARD_LED_RGB 1
#elif defined(IOTAPS_BOARD_LOLIN_S2_MINI)  // catalog: lolin-s2-mini
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(15, HIGH, 0)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_ESP32S3_DEVKITC)  // catalog: esp32-s3-devkitc-1
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(48, RGB, 0)
#define IOTAPS_BOARD_RANK 2
#define IOTAPS_BOARD_LED_RGB 1
#elif defined(IOTAPS_BOARD_XIAO_ESP32S3)  // catalog: xiao-esp32s3
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(21, LOW, 0)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_ESP32C3_DEVKITM)  // catalog: esp32-c3-devkitm-1
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(8, RGB, 9)
#define IOTAPS_BOARD_RANK 2
#define IOTAPS_BOARD_LED_RGB 1
#elif defined(IOTAPS_BOARD_XIAO_ESP32C3)  // catalog: xiao-esp32c3
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(-1, HIGH, 9)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_LOLIN_C3_MINI)  // catalog: lolin-c3-mini
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(7, RGB, 9)
#define IOTAPS_BOARD_RANK 2
#define IOTAPS_BOARD_LED_RGB 1
#elif defined(IOTAPS_BOARD_ESP32C3_SUPERMINI)  // catalog: c3-supermini
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(8, LOW, 9)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_ESP32C6_DEVKITC)  // catalog: esp32-c6-devkitc-1
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(8, RGB, 9)
#define IOTAPS_BOARD_RANK 2
#define IOTAPS_BOARD_LED_RGB 1
#elif defined(IOTAPS_BOARD_XIAO_ESP32C6)  // catalog: xiao-esp32c6
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(15, LOW, 9)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_NODEMCU)  // catalog: nodemcu-1-0
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(2, LOW, 0)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_D1_MINI)  // catalog: d1-mini-and-d1-r2
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(2, LOW, -1)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_HUZZAH)  // catalog: huzzah
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(0, LOW, -1)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_ESP01)  // catalog: esp-01-esp-01s
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(2, LOW, -1)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_PICO_W)  // catalog: raspberry-pi-pico-w
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(-2, HIGH, -1)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_PICO_2_W)  // catalog: raspberry-pi-pico-2-w
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(-2, HIGH, -1)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_MKR_WIFI_1010)  // catalog: mkr-wifi-1010
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(6, HIGH, -1)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_NANO_33_IOT)  // catalog: nano-33-iot
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(13, HIGH, -1)
#define IOTAPS_BOARD_RANK 2
#elif defined(IOTAPS_BOARD_UNO_R4_WIFI)  // catalog: uno-r4-wifi
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(-2, HIGH, -1)
#define IOTAPS_BOARD_RANK 2
// 2. Else the board chosen in the IDE (ARDUINO_<build.board>).
#elif defined(ARDUINO_ESP32_DEV)  // catalog: esp32-dev-module
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(2, HIGH, 0)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_NODEMCU_32S)  // catalog: nodemcu-32s
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(2, HIGH, 0)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_LOLIN32)  // catalog: lolin-d32
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(5, LOW, -1)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_FEATHER_ESP32)  // catalog: huzzah32
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(13, HIGH, -1)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_ESP32S2_DEV)  // catalog: esp32-s2-saola-1
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(18, RGB, 0)
#define IOTAPS_BOARD_RANK 1
#define IOTAPS_BOARD_LED_RGB 1
#elif defined(ARDUINO_LOLIN_S2_MINI)  // catalog: lolin-s2-mini
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(15, HIGH, 0)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_ESP32S3_DEV)  // catalog: esp32-s3-devkitc-1
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(48, RGB, 0)
#define IOTAPS_BOARD_RANK 1
#define IOTAPS_BOARD_LED_RGB 1
#elif defined(ARDUINO_XIAO_ESP32S3)  // catalog: xiao-esp32s3
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(21, LOW, 0)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_ESP32C3_DEV)  // catalog: esp32-c3-devkitm-1
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(8, RGB, 9)
#define IOTAPS_BOARD_RANK 1
#define IOTAPS_BOARD_LED_RGB 1
#elif defined(ARDUINO_XIAO_ESP32C3)  // catalog: xiao-esp32c3
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(-1, HIGH, 9)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_LOLIN_C3_MINI)  // catalog: lolin-c3-mini
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(7, RGB, 9)
#define IOTAPS_BOARD_RANK 1
#define IOTAPS_BOARD_LED_RGB 1
#elif defined(ARDUINO_NOLOGO_ESP32C3_SUPER_MINI)  // catalog: c3-supermini
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(8, LOW, 9)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_ESP32C6_DEV)  // catalog: esp32-c6-devkitc-1
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(8, RGB, 9)
#define IOTAPS_BOARD_RANK 1
#define IOTAPS_BOARD_LED_RGB 1
#elif defined(ARDUINO_XIAO_ESP32C6)  // catalog: xiao-esp32c6
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(15, LOW, 9)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_ESP8266_NODEMCU_ESP12E)  // catalog: nodemcu-1-0
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(2, LOW, 0)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_ESP8266_WEMOS_D1MINI)  // catalog: d1-mini-and-d1-r2
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(2, LOW, -1)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_ESP8266_ADAFRUIT_HUZZAH)  // catalog: huzzah
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(0, LOW, -1)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_RASPBERRY_PI_PICO_W)  // catalog: raspberry-pi-pico-w
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(-2, HIGH, -1)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_RASPBERRY_PI_PICO_2W)  // catalog: raspberry-pi-pico-2-w
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(-2, HIGH, -1)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_SAMD_MKRWIFI1010)  // catalog: mkr-wifi-1010
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(6, HIGH, -1)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_SAMD_NANO_33_IOT)  // catalog: nano-33-iot
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(13, HIGH, -1)
#define IOTAPS_BOARD_RANK 1
#elif defined(ARDUINO_UNOWIFIR4)  // catalog: uno-r4-wifi
#define IOTAPS_BOARD_ROW IOTAPS_PRESET(-2, HIGH, -1)
#define IOTAPS_BOARD_RANK 1
#endif
// clang-format on

// A row's LED of -2 is the core's LED_BUILTIN (the Pico W's LED sits on its Wi-Fi chip); a board
// with no row gets LED_BUILTIN, if its core has one, and no button.
#if !defined(IOTAPS_BOARD_ROW)
#define IOTAPS_BOARD_ROW -2, IOTAPS_LED_HIGH, -1
#define IOTAPS_BOARD_RANK 0
#endif
#if !defined(IOTAPS_BOARD_LED_RGB)
#define IOTAPS_BOARD_LED_RGB 0
#endif
