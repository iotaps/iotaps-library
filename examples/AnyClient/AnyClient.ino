// IoTAPS over a network the library has no adapter for: give it any TLS Client, a function
// that says whether the network is up, and one that loads the root certificate into the
// client. Shown with the ESP32's WiFiClientSecure for brevity.
// This file holds the device secret once filled in: do not share it.
#include <IoTAPS.h>
#include <IoTAPSClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

WiFiClientSecure tls;
IoTAPSClient network(
    tls, [] { return WiFi.status() == WL_CONNECTED; },
    [](const char *pem) {
      tls.setCACert(pem);  // the client must verify the broker
      return true;
    });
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
  WiFi.begin("your-wifi", "your-wifi-password");
  configTime(0, 0, "pool.ntp.org");
  IoTAPS.begin(network, connection());
  timer.setInterval(5000, [] { IoTAPS.virtualWrite(V1, millis() / 1000); });
}

void loop() {
  IoTAPS.run();
  timer.run();
}
