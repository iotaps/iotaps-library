// IoTAPS Library v1: the device's settings from a file. On the device's Connect tab, "Download
// settings" -> iotaps_config.h; put it in this sketch's folder in place of the one here (which
// holds placeholders). The file holds the secret: keep it out of version control.
#include <IoTAPS.h>

#include "iotaps_config.h"

const char WIFI_SSID[] = "your-wifi";
const char WIFI_PASSWORD[] = "your-wifi-password";

IoTAPSTimer timer;

void sendReading() { IoTAPS.virtualWrite(V1, analogRead(A0)); }

void setup() {
  Serial.begin(115200);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, IOTAPS_DEVICE_ID, IOTAPS_DEVICE_SECRET);
  timer.setInterval(60000, sendReading);
}

void loop() {
  IoTAPS.run();
  timer.run();
}
