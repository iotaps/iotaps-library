// IoTAPS Library v1, the #define style: the four lines from the device's Connect tab go above the
// include, and begin() takes only the Wi-Fi. The broker, its port and its root certificates are
// built in. For Ethernet, cellular or Linux: IoTAPS.begin() (or IoTAPS.begin(network)).
//
// It sends a reading on V1 every minute and switches a relay from V10. The board's own LED shows
// what the library does (setup, connecting, running...) and its BOOT/FLASH button, held 5 s and
// released, forgets the Wi-Fi.
#define IOTAPS_FIRMWARE      "define-style 1.0.0"  // shown as the device's firmware
#define IOTAPS_TEMPLATE_ID   "tpl_7k2m9qx4hp"      // Connect tab: Device type ID
#define IOTAPS_DEVICE_ID     "dev_7k2m9qx4hp"      // Connect tab: Device ID
#define IOTAPS_DEVICE_SECRET "paste-the-secret"    // Connect tab: Device key
#include <IoTAPS.h>

#define WIFI_SSID     "your-wifi"
#define WIFI_PASSWORD "your-wifi-password"

#define RELAY_PIN 5

IOTAPS_WRITE(V10) {
  digitalWrite(RELAY_PIN, param.asInt() ? HIGH : LOW);
  IoTAPS.virtualWrite(V10, param.asInt());  // the switch settles on what the board did
}

void setup() {
  Serial.begin(115200);
  pinMode(RELAY_PIN, OUTPUT);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD);
}

void loop() {
  IoTAPS.run();  // never waits for the network
  IOTAPS_EVERY_N_MINUTES(1) { IoTAPS.virtualWrite(V1, analogRead(A0)); }
}
