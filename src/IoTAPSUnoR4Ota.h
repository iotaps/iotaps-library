// Updates over the air on the UNO R4 WiFi. Include this beside
// <IoTAPS.h>. The image comes through the board, not the Wi-Fi module: the library downloads it
// over its own TLS connection, checks the order's Ed25519 signature and the image's size and
// SHA-256 as every board does, and writes it to the ESP32-S3 module's file system as it arrives.
// Only once the image matched does the module check the file's own header (OTAUpdate::verify) and
// write it into the RA4M1 (OTAUpdate::update), which then restarts. The module never downloads
// anything itself, so it installs only what the board checked.
// The image is an Arduino ".ota" file (the sketch's .bin compressed with its header, the format the
// core's OTAUpdate examples use), uploaded as one of your builds in the console. Needs the Wi-Fi
// module firmware 0.4.1 or newer (Tools > Firmware updater).
// Without this header the UNO R4 WiFi reports "no-ota".
#pragma once
#include "IoTAPS.h"
#if defined(ARDUINO_UNOR4_WIFI)
#include <OTAUpdate.h>
#include <WiFiFileSystem.h>
#include "iotaps/Ports.h"

namespace iotaps {

class UnoR4Updater : public Updater {
 public:
  static constexpr const char *PATH = "/update.bin";
  // The RA4M1's program flash: an image never needs more.
  size_t space() override { return 256UL * 1024UL; }

  bool begin(size_t size, String &why) override {
    if (size > space()) {
      why = "the image is larger than the board's flash";
      return false;
    }
    files_.mount(true);
    // An empty file to append to.
    files_.writefile(PATH, "", 0, WIFI_FILE_WRITE);
    open_ = true;
    return true;
  }

  bool write(const uint8_t *data, size_t length, String &why) override {
    if (!open_) {
      why = "no image";
      return false;
    }
    // The module takes a few hundred bytes per command.
    for (size_t at = 0; at < length;) {
      size_t chunk = length - at > 512 ? 512 : length - at;
      if (files_.writefile(PATH, (const char *)data + at, chunk, WIFI_FILE_APPEND) != chunk) {
        why = "cannot write the image to the Wi-Fi module";
        return false;
      }
      at += chunk;
    }
    return true;
  }

  // Called only after the library matched the image's SHA-256 (Ports.h).
  bool end(String &why) override {
    if (!open_) {
      why = "no image";
      return false;
    }
    open_ = false;
    int code = ota_.begin(PATH);
    if (code != OTAUpdate::OTA_ERROR_NONE) {
      why = "the Wi-Fi module refused the update (begin " + String(code) + "): update its firmware";
      return false;
    }
    code = ota_.verify();
    if (code != OTAUpdate::OTA_ERROR_NONE) {
      why = "the image is not an UNO R4 .ota file (verify " + String(code) + ")";
      return false;
    }
    code = ota_.update(PATH);
    if (code != OTAUpdate::OTA_ERROR_NONE) {
      why = "the Wi-Fi module could not write the image (update " + String(code) + ")";
      return false;
    }
    return true;  // the library restarts the board into it
  }

  void abort() override {
    if (open_) files_.writefile(PATH, "", 0, WIFI_FILE_DELETE);
    open_ = false;
  }

 private:
  WiFiFileSystem files_;
  OTAUpdate ota_;
  bool open_ = false;
};

Updater *boardUpdater() {
  static UnoR4Updater updater;
  return &updater;
}

}  // namespace iotaps
#endif
