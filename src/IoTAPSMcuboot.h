// Updates over the air on the Portenta H7, GIGA R1 WiFi and Opta,
// through the MCUboot bootloader. Include this beside <IoTAPS.h>. The board then:
// - checks the update order's Ed25519 signature and the image's size and SHA-256 as every board
//   does, writing the image to the QSPI flash (partition 2, FAT, /fs/update.bin) as it arrives;
// - only once the image matched, asks MCUboot to try it at the next start, and restarts;
// - keeps the new firmware when it reaches IoTAPS, and restarts into the previous one when it has
//   not after 10 minutes with the network up, or an hour in all (MCUboot then swaps back).
// What the board needs, once (README, "Updates over the air"):
// 1. The MCUboot bootloader: File > Examples > STM32H747_System > STM32H747_manageBootloader,
//    choosing MCUboot (keep the default keys, or flash your own with MCUboot > enableSecurity).
// 2. A FAT file system on the QSPI flash's second partition: Examples > STM32H747_System >
//    QSPIFormat (partition scheme 1 or 2).
// 3. Every sketch built with Tools > Security setting > "Signature + Encryption": MCUboot runs only
//    images signed with its keys. Upload that build's .bin as one of your builds in the console.
// Without this header these boards say "no-ota" and carry none of it.
#pragma once
#include "IoTAPS.h"
#if defined(ARDUINO_PORTENTA_H7_M7) || defined(ARDUINO_GIGA) || defined(ARDUINO_OPTA)
#include <MCUboot.h>
#include <stdio.h>
#include "bootutil/bootutil_public.h"
#include "flash_map_backend/secondary_bd.h"
#include "mcuboot_config/mcuboot_config.h"
#include "iotaps/Ports.h"

namespace mbed {
class FATFileSystem;
}
// MCUboot's secondary slot is /fs/update.bin on the QSPI flash; the library mounts it as "fs"
// (flash_map_backend/secondary_bd.cpp, which defines this without declaring it in a header).
mbed::FATFileSystem *get_filesystem(void);

namespace iotaps {

class McubootUpdater : public Updater {
 public:
  static constexpr const char *PATH = "/fs/update.bin";

  size_t space() override { return MCUBOOT_SLOT_SIZE; }

  bool begin(size_t size, String &why) override {
    abort();
    if (size > MCUBOOT_SLOT_SIZE) {
      why = "the image does not fit the MCUboot slot";
      return false;
    }
    if (get_filesystem() == nullptr || (file_ = fopen(PATH, "wb")) == nullptr) {
      why = "no file system on the QSPI flash: run the QSPIFormat example (partition 2, FAT)";
      return false;
    }
    written_ = 0;
    return true;
  }

  bool write(const uint8_t *data, size_t length, String &why) override {
    if (file_ == nullptr || fwrite(data, 1, length, file_) != length) {
      why = "cannot write the image to the QSPI flash";
      return false;
    }
    written_ += length;
    return true;
  }

  // Called only after the library matched the image's SHA-256 (Ports.h: it holds the last bytes
  // back until then): pad to the slot as MCUboot expects, and ask it to try the image once.
  bool end(String &why) override {
    if (file_ == nullptr) {
      why = "no image";
      return false;
    }
    static const uint8_t blank[256] = {
#define IOTAPS_FF16 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
        IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16,
        IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16, IOTAPS_FF16,
#undef IOTAPS_FF16
    };
    while (written_ < MCUBOOT_SLOT_SIZE) {
      size_t chunk = MCUBOOT_SLOT_SIZE - written_ < sizeof(blank) ? MCUBOOT_SLOT_SIZE - written_ : sizeof(blank);
      if (fwrite(blank, 1, chunk, file_) != chunk) {
        why = "cannot pad the image on the QSPI flash";
        abort();
        return false;
      }
      written_ += chunk;
    }
    bool closed = fclose(file_) == 0;
    file_ = nullptr;
    if (!closed) {
      why = "cannot close the image on the QSPI flash";
      remove(PATH);
      return false;
    }
    // A test swap: MCUboot goes back to this firmware unless the new one confirms itself.
    MCUboot::applyUpdate(false);
    return true;
  }

  void abort() override {
    if (file_ != nullptr) fclose(file_);
    file_ = nullptr;
    if (written_ > 0) remove(PATH);
    written_ = 0;
  }

  bool trialBoot() override { return boot_swap_type() == BOOT_SWAP_TYPE_REVERT; }
  void confirm() override { MCUboot::confirmSketch(); }

 private:
  FILE *file_ = nullptr;
  size_t written_ = 0;
};

Updater *boardUpdater() {
  static McubootUpdater updater;
  return &updater;
}

}  // namespace iotaps
#endif
