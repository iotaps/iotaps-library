// IoTAPS Library v1: no Wi-Fi in the sketch, set from a phone over Bluetooth. The first time, open
// the device's Connect tab in Chrome (Android, or a computer with Bluetooth), choose "Set up Wi-Fi
// over Bluetooth", pick this board ("IoTAPS-<device ID>"), and send your network with its password.
// The setup code is filled in for you (it is also on Serial). The board keeps the Wi-Fi; hold
// pin 0 LOW for 5 s to forget it. ESP32, -S3, -C3, -C6: choose Tools > Partition Scheme >
// "Minimal SPIFFS (1.9MB APP with OTA)".
#include <IoTAPS.h>
#include <IoTAPSBleSetup.h>  // Bluetooth setup
const char DEVICE_ID[] = "dev_7k2m9qx4hp";        // Connect tab: Device ID
const char DEVICE_SECRET[] = "paste-the-secret";  // Connect tab: Secret
IoTAPSTimer timer;
void sendReading() { IoTAPS.virtualWrite(V1, analogRead(A0)); }
void setup() {
  Serial.begin(115200);
  IoTAPSConfig config;
  config.deviceId = DEVICE_ID;
  config.secret = DEVICE_SECRET;
  config.setupPin = 0;  // the BOOT button on most ESP32 boards
  IoTAPS.begin(nullptr, nullptr, config);
  timer.setInterval(60000, sendReading);
}
void loop() {
  IoTAPS.run();
  timer.run();
}
