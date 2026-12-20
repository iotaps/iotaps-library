// Updates over the air on the MKR WiFi 1010 and the Nano 33 IoT.
// Include this beside <IoTAPS.h>. It links the core's SNU loader (16 KB at the start of the
// sketch), which flashes /fs/UPDATE.BIN from the NINA module's storage when the board starts.
// The library downloads the image over its own TLS connection and checks the order's Ed25519
// signature and the image's size and SHA-256 as every board does, writing it to /fs/UPDATE.TMP on
// the NINA module as it arrives. Only once the image matched does this read the file back, check
// it holds the same bytes, and name it UPDATE.BIN; the board then restarts into the loader. So the
// loader only ever finds an image the board checked, and the board's own flash never has to hold
// two copies.
// The image is the sketch's plain .bin (Sketch > Export Compiled Binary, not "with bootloader") of a
// sketch that includes this header too: its first 16 KB must be the same loader as the board's,
// or the update is refused before anything is written over. There is no trial boot: a new image
// that cannot connect needs a USB upload. Keep the NINA firmware current (Tools > Firmware
// Updater): the file commands are a later addition to it. Without this header these
// boards report "no-ota".
#pragma once
#include "IoTAPS.h"
#if defined(ARDUINO_SAMD_MKRWIFI1010) || defined(ARDUINO_SAMD_NANO_33_IOT)
#include <SNU.h>
#include <WiFiNINA.h>
#include "iotaps/Ports.h"
#include "iotaps/Sha256.h"

namespace iotaps {

class SamdUpdater : public Updater {
 public:
  static constexpr const char *TEMP = "/fs/UPDATE.TMP";
  static constexpr const char *READY = "/fs/UPDATE.BIN";
  static constexpr uint32_t SKETCH_START = 0x2000;  // after the 8 KB USB bootloader
  static constexpr uint32_t LOADER_SIZE = 0x4000;   // the SNU loader at the sketch's start
  static constexpr size_t PIECE = 128;              // the NINA answers at most 255 bytes a command

  size_t space() override { return 0x40000UL - SKETCH_START; }

  bool begin(size_t size, String &why) override {
    if (size <= LOADER_SIZE || size > space()) {
      why = size <= LOADER_SIZE ? "the image is too small to be a sketch" : "the image is larger than the board's flash";
      return false;
    }
    WiFiStorage.remove(TEMP);
    WiFiStorage.remove(READY);
    written_ = 0;
    size_ = size;
    hash_.reset();
    open_ = true;
    return true;
  }

  bool write(const uint8_t *data, size_t length, String &why) override {
    if (!open_) {
      why = "no image";
      return false;
    }
    // The image must start with this board's loader: a .bin without it (or for another board)
    // would leave the board unable to take the next update.
    const uint8_t *loader = reinterpret_cast<const uint8_t *>(SKETCH_START);
    for (size_t i = 0; i < length && written_ + i < LOADER_SIZE; i++) {
      if (data[i] != loader[written_ + i]) {
        why = "the image is not a sketch for this board built with <IoTAPSSamdOta.h>";
        return false;
      }
    }
    for (size_t at = 0; at < length;) {
      size_t piece = length - at > PIECE ? PIECE : length - at;
      WiFiStorage.write(TEMP, written_ + at, const_cast<uint8_t *>(data + at), piece);
      at += piece;
    }
    hash_.update(data, length);
    written_ += length;
    return true;
  }

  // Called only after the library matched the image's SHA-256 (Ports.h).
  bool end(String &why) override {
    if (!open_) {
      why = "no image";
      return false;
    }
    open_ = false;
    uint32_t stored = 0;
    if (written_ != size_ || !WiFiStorage.exists(TEMP, &stored) || stored != size_) {
      why = "the Wi-Fi module did not keep the whole image";
      WiFiStorage.remove(TEMP);
      return false;
    }
    // WiFiStorage.write() reports no errors: read the file back and compare.
    uint8_t want[32], got[32], piece[PIECE];
    hash_.finish(want);
    Sha256 check;
    for (uint32_t at = 0; at < size_;) {
      uint32_t n = size_ - at > PIECE ? PIECE : size_ - at;
      WiFiStorage.read(TEMP, at, piece, n);
      check.update(piece, n);
      at += n;
    }
    check.finish(got);
    if (memcmp(want, got, sizeof(want)) != 0) {
      why = "the image stored on the Wi-Fi module differs from the one downloaded";
      WiFiStorage.remove(TEMP);
      return false;
    }
    if (!WiFiStorage.rename(TEMP, READY)) {
      why = "cannot hand the image to the loader";
      WiFiStorage.remove(TEMP);
      return false;
    }
    return true;  // the library restarts the board; the loader flashes UPDATE.BIN
  }

  void abort() override {
    if (open_) WiFiStorage.remove(TEMP);
    open_ = false;
  }

 private:
  Sha256 hash_;
  size_t written_ = 0;
  size_t size_ = 0;
  bool open_ = false;
};

Updater *boardUpdater() {
  static SamdUpdater updater;
  return &updater;
}

}  // namespace iotaps
#endif
