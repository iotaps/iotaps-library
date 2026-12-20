// Updates over the air on the Nano RP2040 Connect. Include this beside
// <IoTAPS.h>. It links the core's SFU loader (the first 64 KB of the sketch), which flashes
// /ota/UPDATE.BIN from a FAT file system in the last megabyte of the board's 16 MB flash when the
// board starts. The library downloads the image over its own TLS connection and checks the order's
// Ed25519 signature and the image's size and SHA-256 as every board does, writing it to
// /ota/UPDATE.TMP as it arrives. Only once the image matched does this read the file back, check it
// holds the same bytes, and name it UPDATE.BIN; the board then restarts into the loader. So the
// loader only ever finds an image the board checked.
// The image is the sketch's .bin (Sketch > Export Compiled Binary) of a sketch that includes this
// header too: its first 64 KB must be the same loader as the board's, or the update is refused
// before anything is written over. There is no trial boot: a new image that cannot connect needs
// a USB upload. The file system is formatted the first time it is needed.
// Without this header the board reports "no-ota".
#pragma once
#include "IoTAPS.h"
#if defined(ARDUINO_NANO_RP2040_CONNECT)
#include <SFU.h>
#include <stdio.h>
#include <string.h>
#include "iotaps/Ports.h"
#include "iotaps/Sha256.h"

namespace iotaps {

class NanoRp2040Updater : public Updater {
 public:
  static constexpr const char *TEMP = "/ota/UPDATE.TMP";
  static constexpr const char *READY = "/ota/UPDATE.BIN";
  static constexpr uint32_t FLASH_START = 0x10000000;  // XIP_BASE
  static constexpr uint32_t LOADER_SIZE = 0x10000;     // the SFU loader at the sketch's start

  // The loader's file system is 1 MB; leave room for FAT's own tables.
  size_t space() override { return 0x100000UL - 0x10000UL; }

  bool begin(size_t size, String &why) override {
    if (size <= LOADER_SIZE || size > space()) {
      why = size <= LOADER_SIZE ? "the image is too small to be a sketch" : "the image is larger than the update storage";
      return false;
    }
    if (!mounted_) {
      if (SFU::begin() != 0) {
        why = "cannot open the update storage";
        return false;
      }
      mounted_ = true;
    }
    remove(READY);
    file_ = fopen(TEMP, "wb");
    if (file_ == nullptr) {
      why = "cannot create the image file";
      return false;
    }
    written_ = 0;
    size_ = size;
    hash_.reset();
    return true;
  }

  bool write(const uint8_t *data, size_t length, String &why) override {
    if (file_ == nullptr) {
      why = "no image";
      return false;
    }
    // The image must start with this board's loader: one without it would leave the board unable
    // to take the next update.
    const uint8_t *loader = reinterpret_cast<const uint8_t *>(FLASH_START);
    for (size_t i = 0; i < length && written_ + i < LOADER_SIZE; i++) {
      if (data[i] != loader[written_ + i]) {
        why = "the image is not a sketch for this board built with <IoTAPSNanoRp2040Ota.h>";
        return false;
      }
    }
    if (fwrite(data, 1, length, file_) != length) {
      why = "cannot write the image to the update storage";
      return false;
    }
    hash_.update(data, length);
    written_ += length;
    return true;
  }

  // Called only after the library matched the image's SHA-256 (Ports.h).
  bool end(String &why) override {
    if (file_ == nullptr) {
      why = "no image";
      return false;
    }
    bool closed = fclose(file_) == 0;
    file_ = nullptr;
    if (!closed || written_ != size_) {
      why = "the update storage did not keep the whole image";
      remove(TEMP);
      return false;
    }
    uint8_t want[32], got[32], piece[256];
    hash_.finish(want);
    Sha256 check;
    size_t read = 0;
    FILE *in = fopen(TEMP, "rb");
    if (in != nullptr) {
      for (size_t n; (n = fread(piece, 1, sizeof(piece), in)) > 0;) {
        check.update(piece, n);
        read += n;
      }
      fclose(in);
    }
    check.finish(got);
    if (read != size_ || memcmp(want, got, sizeof(want)) != 0) {
      why = "the stored image differs from the one downloaded";
      remove(TEMP);
      return false;
    }
    if (rename(TEMP, READY) != 0) {
      why = "cannot hand the image to the loader";
      remove(TEMP);
      return false;
    }
    return true;  // the library restarts the board; the loader flashes UPDATE.BIN
  }

  void abort() override {
    if (file_ != nullptr) {
      fclose(file_);
      file_ = nullptr;
      remove(TEMP);
    }
  }

 private:
  Sha256 hash_;
  FILE *file_ = nullptr;
  size_t written_ = 0;
  size_t size_ = 0;
  bool mounted_ = false;
};

Updater *boardUpdater() {
  static NanoRp2040Updater updater;
  return &updater;
}

}  // namespace iotaps
#endif
