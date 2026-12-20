// IoTAPS over the ESP32's own Ethernet (WT32-ETH01, Olimex ESP32-POE, LilyGO T-ETH...).
// Updates over the air and USB setup work as on Wi-Fi. Arduino core for ESP32 3.x.
// This file holds the device secret once filled in: do not share it.
#include <IoTAPS.h>
#include <IoTAPSEsp32Ethernet.h>

IoTAPSEsp32Ethernet ethernet;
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
  // The PHY of your board: WT32-ETH01 is ETH.begin(ETH_PHY_LAN8720, 1, 23, 18, 16, ETH_CLOCK_GPIO0_IN).
  ETH.begin();
  IoTAPS.begin(ethernet, connection());
  timer.setInterval(5000, [] { IoTAPS.virtualWrite(V1, temperatureRead()); });
}

void loop() {
  IoTAPS.run();
  timer.run();
}
