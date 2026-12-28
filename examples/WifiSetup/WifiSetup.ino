// IoTAPS Library v1: no Wi-Fi in the sketch. The first time, the board opens the Wi-Fi
// "IoTAPS-<device ID>": join it from a phone with the password printed on Serial (and on the
// device's Connect tab), and the setup page opens (else open http://192.168.4.1). Pick your
// network, type its password and the setup code (on Serial and the Connect tab too). Or send the
// Wi-Fi from the Connect tab over USB. The board keeps it; hold pin 0 LOW for 5 s to forget it.
// ESP32: choose Tools > Partition Scheme > "Minimal SPIFFS (1.9MB APP with OTA)".
#include <IoTAPS.h>
#include <IoTAPSWifiSetup.h>  // the hotspot page
const char DEVICE_ID[] = "dev_7k2m9qx4hp";        // Connect tab: Device ID
const char DEVICE_SECRET[] = "paste-the-secret";  // Connect tab: Secret

IoTAPSTimer timer;

void sendReading() { IoTAPS.virtualWrite(V1, analogRead(A0)); }

void setup() {
  Serial.begin(115200);
  IoTAPSConfig config;
  config.deviceId = DEVICE_ID;
  config.secret = DEVICE_SECRET;
  config.setupPin = 0;  // the BOOT / FLASH button on most ESP boards
  IoTAPS.begin(nullptr, nullptr, config);
  timer.setInterval(60000, sendReading);
}

void loop() {
  IoTAPS.run();
  timer.run();
}
