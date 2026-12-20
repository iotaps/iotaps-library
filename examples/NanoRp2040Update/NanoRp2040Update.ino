// IoTAPS Library v1 on the Nano RP2040 Connect with updates over the air. The board downloads and
// checks each image itself, keeps it in the last megabyte of its flash, and the core's loader
// installs it at the next start. Upload new versions as the .bin of Sketch > Export Compiled Binary
// (a sketch that includes <IoTAPSNanoRp2040Ota.h> too) under the device's Firmware tab > Your own
// code.
#include <IoTAPS.h>
#include <IoTAPSNanoRp2040Ota.h>  // updates over the air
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
