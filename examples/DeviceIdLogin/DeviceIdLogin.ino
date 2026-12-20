// IoTAPS Library v1: the device ID and the secret from the device's Connect tab are all a sketch
// needs. The broker, its port and its root certificates come from the library (Defaults.h).
//
// It sends the reading of a pin on V1 every 60 seconds and switches the LED from V10.
#define IOTAPS_STATUS_LED -1  // this sketch drives the board's LED itself (V10): no status LED
#include <IoTAPS.h>

const char WIFI_SSID[] = "your-wifi";
const char WIFI_PASSWORD[] = "your-wifi-password";
const char DEVICE_ID[] = "dev_7k2m9qx4hp";   // Connect tab: Device ID
const char DEVICE_SECRET[] = "paste-the-secret";  // Connect tab: Secret

#ifndef LED_BUILTIN
#define LED_BUILTIN 2
#endif

IoTAPSTimer timer;

IOTAPS_WRITE(V10) {
  digitalWrite(LED_BUILTIN, param.asInt() ? HIGH : LOW);
  IoTAPS.virtualWrite(V10, param.asInt());
}

void sendReading() { IoTAPS.virtualWrite(V1, analogRead(A0)); }

void setup() {
  Serial.begin(115200);
  pinMode(LED_BUILTIN, OUTPUT);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, DEVICE_ID, DEVICE_SECRET);
  timer.setInterval(60000, sendReading);
}

void loop() {
  IoTAPS.run();  // never waits for the network
  timer.run();
}
