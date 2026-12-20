// IoTAPS: a Terminal widget on V30 that answers what you type, a joystick on V31 and a time
// input on V32.
//
// In IoTAPS, give the device's template the datastreams V30 "Terminal", V31 "Joystick" and
// V32 "Schedule", all three text and writable. On a dashboard, add a Terminal, a Joystick and
// a Time input on them. Copy the connection from the device's Connect tab below.
//
// Libraries: IoTAPS, "MQTT" by Joel Gaehwiler (2.5 or newer), "ArduinoJson" by Benoit Blanchon (7.x).
// This file holds the device secret once filled in: do not share it.
#include <IoTAPS.h>

const char WIFI_SSID[] = "your-wifi";
const char WIFI_PASSWORD[] = "your-wifi-password";

const char ROOT_CA[] = R"PEM(
-----BEGIN CERTIFICATE-----
...
-----END CERTIFICATE-----
)PEM";

// A line typed in the Terminal widget. Lines printed to IoTAPS.terminal show up in it.
IOTAPS_WRITE(V30) {
  String line = param.asStr();
  line.trim();
  if (line == "help") {
    IoTAPS.terminal.println("Commands: help, uptime, heap");
  } else if (line == "uptime") {
    IoTAPS.terminal.printf("Up for %lu s\n", millis() / 1000);
  } else if (line == "heap") {
    IoTAPS.terminal.printf("Free memory: %u bytes\n", (unsigned)ESP.getFreeHeap());
  } else {
    IoTAPS.terminal.print("Unknown command: ");
    IoTAPS.terminal.println(line);
  }
}

// The joystick sends "x,y", each from -100 to 100, up and right positive.
IOTAPS_WRITE(V31) {
  int x = param[0].asInt();
  int y = param[1].asInt();
  Serial.printf("Joystick %d, %d\n", x, y);
}

// The time input sends "start=08:00;stop=17:00;days=12345;tz=Europe/Berlin".
IOTAPS_WRITE(V32) {
  TimeInputParam schedule(param);
  if (!schedule.isValid()) return;
  IoTAPS.terminal.printf("On at %02d:%02d", schedule.getStartHour(), schedule.getStartMinute());
  if (schedule.hasStopTime()) IoTAPS.terminal.printf(", off at %02d:%02d", schedule.getStopHour(), schedule.getStopMinute());
  IoTAPS.terminal.printf(" (%s)", schedule.getTZ().c_str());
  IoTAPS.terminal.print(schedule.isWeekdaySelected(6) || schedule.isWeekdaySelected(7) ? ", weekends too" : ", weekdays");
  IoTAPS.terminal.println();
}

IOTAPS_CONNECTED() {
  IoTAPS.terminal.println("Connected. Type help.");
}

void setup() {
  Serial.begin(115200);
  IoTAPSConfig config;
  config.deviceName = "My device";
  config.host = "mqtt.iotaps.com";
  config.port = 8883;
  config.clientId = "dev_...";
  config.username = "cred_...";
  config.password = "...";
  config.topic = "v1/.../telemetry";
  config.rootCa = ROOT_CA;
  IoTAPS.terminal.attach(V30);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, config);
}

void loop() {
  IoTAPS.run();
}
