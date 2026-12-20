// IoTAPS Library v1 on a Portenta H7, GIGA R1 WiFi or Opta with updates over the air (MCUboot).
// Once per board: the MCUboot bootloader (STM32H747_System > STM32H747_manageBootloader) and a FAT
// file system on the QSPI flash (STM32H747_System > QSPIFormat). Build every version with
// Tools > Security setting > "Signature + Encryption", and upload that .bin under the device's
// Firmware tab > Your own code > Your builds for updates over the air.
#include <IoTAPS.h>
#include <IoTAPSMcuboot.h>  // updates over the air through MCUboot
const char WIFI_SSID[] = "your-wifi";
const char WIFI_PASSWORD[] = "your-wifi-password";
const char DEVICE_ID[] = "dev_7k2m9qx4hp";        // Connect tab: Device ID
const char DEVICE_SECRET[] = "paste-the-secret";  // Connect tab: Secret
IoTAPSTimer timer;
void sendReading() { IoTAPS.virtualWrite(V1, analogRead(A0)); }
void setup() {
  Serial.begin(115200);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, DEVICE_ID, DEVICE_SECRET);
  timer.setInterval(60000, sendReading);
}
void loop() {
  IoTAPS.run();
  timer.run();
}
