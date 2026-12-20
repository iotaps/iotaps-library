// IoTAPS over a SIM800 modem with "TinyGSM". TLS on the board with "SSLClient" (the SIM800's own TLS is too old).
// Wiring here: an ESP32 with the modem on Serial1, RX 26 / TX 27.
// This file holds the device secret once filled in: do not share it.
#define TINY_GSM_MODEM_SIM800
#include <TinyGsmClient.h>
#include <IoTAPS.h>
#include <IoTAPSCellular.h>

TinyGsm modem(Serial1);
IoTAPSCellular cellular(modem, "internet");  // your operator's APN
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
  Serial1.begin(115200, SERIAL_8N1, 26, 27);
  IoTAPS.begin(cellular, connection());
  timer.setInterval(30000, [] { IoTAPS.virtualWrite(V1, temperatureRead()); });  // mind the data plan
}

void loop() {
  IoTAPS.run();
  timer.run();
}
