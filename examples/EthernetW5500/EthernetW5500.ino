// IoTAPS over a W5500 / W5100 Ethernet chip ("Ethernet" library), TLS by "SSLClient".
// Boards with 32 KB of RAM or more: UNO R4, MKR, Zero, Due, Teensy, ESP32, RP2040, STM32.
// This file holds the device secret once filled in: do not share it.
#include <IoTAPS.h>
#include <IoTAPSEthernet.h>

byte mac[] = {0x02, 0x10, 0x20, 0x30, 0x40, 0x50};  // locally administered: unique on your network
IoTAPSEthernet ethernet(mac, 10);                    // CS pin of the Ethernet chip
const char ROOT_CA[] = R"PEM(
-----BEGIN CERTIFICATE-----
...
-----END CERTIFICATE-----
)PEM";

IoTAPSConfig connection() {
  IoTAPSConfig config;
  config.deviceName = "My device";
  config.host = "mqtt.iotaps.com";
  config.port = 8883;
  config.clientId = "dev_...";   // the device id
  config.username = "cred_...";  // the credential id
  config.password = "...";       // the credential secret
  config.topic = "v1/.../telemetry";
  config.rootCa = ROOT_CA;
  return config;
}

IoTAPSTimer timer;

IOTAPS_WRITE(V10) { IoTAPS.virtualWrite(V10, param.asInt()); }

void setup() {
  Serial.begin(115200);
  IoTAPS.begin(ethernet, connection());
  timer.setInterval(5000, [] { IoTAPS.virtualWrite(V1, millis() / 1000); });  // read your sensor there
}

void loop() {
  IoTAPS.run();
  timer.run();
}
