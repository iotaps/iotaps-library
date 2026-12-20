// IoTAPS: a reading on V1 every 5 seconds and an LED the dashboard switches on V10.
//
// In IoTAPS, give the device's template two datastreams: V1 "Temperature" (double, °C) and
// V10 "LED" (integer 0 to 1, writable). On a dashboard, add a Gauge on V1 and a Toggle on V10
// with "Switches the device" ticked. Copy the connection from the device's Connect tab below.
//
// Libraries: IoTAPS, "MQTT" by Joel Gaehwiler (2.5 or newer), "ArduinoJson" by Benoit Blanchon (7.x).
// This file holds the device secret once filled in: do not share it.
#include <IoTAPS.h>

const char WIFI_SSID[] = "your-wifi";
const char WIFI_PASSWORD[] = "your-wifi-password";

// The root certificate(s) of the broker, from the Connect tab.
const char ROOT_CA[] = R"PEM(
-----BEGIN CERTIFICATE-----
...
-----END CERTIFICATE-----
)PEM";

const int LED_PIN = 2;  // the blue LED of most ESP32 boards; on a NodeMCU (ESP8266) it is D4, lit when LOW

IoTAPSTimer timer;

// A command from the dashboard. Reporting the value back lets the Toggle settle; the last
// command arrives again after every reconnection, so the LED comes back as it was.
IOTAPS_WRITE(V10) {
  int on = param.asInt();
  digitalWrite(LED_PIN, on ? HIGH : LOW);
  IoTAPS.virtualWrite(V10, on);
}

void sendReadings() {
#if defined(ESP32)
  IoTAPS.virtualWrite(V1, temperatureRead());  // the chip's own temperature
#else
  IoTAPS.virtualWrite(V1, 20.0 + (millis() / 1000 % 60) / 10.0);  // a sample value: read your sensor here
#endif
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  IoTAPSConfig config;
  config.deviceName = "My device";
  config.host = "mqtt.iotaps.com";
  config.port = 8883;
  config.clientId = "dev_...";   // the device id
  config.username = "cred_...";  // the credential id
  config.password = "...";       // the credential secret
  config.topic = "v1/.../telemetry";
  config.rootCa = ROOT_CA;
  config.ledPin = LED_PIN;
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, config);
  timer.setInterval(5000L, sendReadings);
}

void loop() {
  IoTAPS.run();
  timer.run();
}
