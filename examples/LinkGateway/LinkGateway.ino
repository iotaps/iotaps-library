// An ESP32 or an ESP8266 (ESP-01) as the IoTAPS gateway of an Arduino Uno, Nano or Mega running
// examples/LinkUno: no PC needed. The gateway holds the device ID, the secret and TLS; the Uno
// speaks link protocol 1 over its serial port. Offline, the Uno keeps running on its own.
//
// Wiring (115200 baud): the Uno's TX to the gateway's RX through a divider (5 V to 3.3 V: 1 kΩ in
// series, 2 kΩ to GND), the gateway's TX to the Uno's RX, and GND to GND.
//   ESP32:  RX GPIO16, TX GPIO17 (Serial2)
//   ESP-01: RX GPIO0, TX GPIO2 (SoftwareSerial); both must be high at boot, which the Uno's idle
//           TX line keeps them.
#include <IoTAPS.h>
#include <IoTAPSGateway.h>
#if !defined(ESP32)
#include <SoftwareSerial.h>
SoftwareSerial toBoard(0, 2);
#endif
const char WIFI_SSID[] = "your-wifi";
const char WIFI_PASSWORD[] = "your-wifi-password";
const char DEVICE_ID[] = "dev_7k2m9qx4hp";        // Connect tab: Device ID
const char DEVICE_SECRET[] = "paste-the-secret";  // Connect tab: Secret
IoTAPSGateway gateway;
void setup() {
  Serial.begin(115200);  // the log
#if defined(ESP32)
  Serial2.begin(115200, SERIAL_8N1, 16, 17);
  gateway.begin(Serial2);
#else
  toBoard.begin(115200);
  gateway.begin(toBoard);
#endif
  IoTAPSConfig config;
  config.deviceId = DEVICE_ID;
  config.secret = DEVICE_SECRET;
  config.firmware = "iotaps-gateway-esp " IOTAPS_VERSION;
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, config);
}
void loop() {
  gateway.run();  // frames from and to the board
  IoTAPS.run();
}
