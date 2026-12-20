// IoTAPS Library: lifecycle hooks and industrial safeguards. A machine that must never be restarted or
// updated in the middle of a job decides when the library may do either.
//
// - heartbeatSeconds / keepAliveSeconds / linkTimeoutMs: how fast IoTAPS sees the device go
//   offline, and how fast the board notices a dead connection.
// - offlineRestartMs = 0: the board never restarts for being offline.
// - iotapsOtaAllowed() / iotapsConsoleAllowed(): updates and the USB console's Set up wait
//   until the machine is idle. iotapsOtaFailed(): a failed update; the board keeps running.
// - IOTAPS_DISCONNECTED() and IOTAPS_WRITE_DEFAULT().
//
// Libraries: IoTAPS, "MQTT" by Joel Gaehwiler (2.5 or newer), "ArduinoJson" 7.x.
// This file holds the device secret once filled in: do not share it.
#include <IoTAPS.h>

const char WIFI_SSID[] = "your-wifi";
const char WIFI_PASSWORD[] = "your-wifi-password";
const char ROOT_CA[] = R"PEM(
-----BEGIN CERTIFICATE-----
...
-----END CERTIFICATE-----
)PEM";

const int RUN_PIN = 4;  // HIGH while the machine runs a job
bool jobRunning() { return digitalRead(RUN_PIN) == HIGH; }

// Updates restart the board when they finish: only between jobs.
bool iotapsOtaAllowed() { return !jobRunning(); }
// The console's Set up and Forget restart the board too.
bool iotapsConsoleAllowed() { return !jobRunning(); }
void iotapsOtaFailed() { Serial.println("Update failed; still running the old firmware"); }

IOTAPS_CONNECTED() { IoTAPS.virtualWrite("job_running", jobRunning()); }
IOTAPS_DISCONNECTED() { Serial.println("Offline: the machine keeps running, values wait"); }

// Every command no IOTAPS_WRITE took.
IOTAPS_WRITE_DEFAULT() {
  Serial.print("No handler for ");
  Serial.print(key);
  Serial.print(" = ");
  Serial.println(param.asStr());
}

IoTAPSTimer timer;

void setup() {
  Serial.begin(115200);
  pinMode(RUN_PIN, INPUT);
  IoTAPSConfig config;
  config.deviceName = "Press 1";
  config.host = "mqtt.iotaps.com";
  config.clientId = "dev_...";
  config.username = "cred_...";
  config.password = "...";
  config.topic = "v1/.../telemetry";
  config.rootCa = ROOT_CA;
  config.heartbeatSeconds = 60;   // offline within 3 minutes even if the broker loses the will
  config.keepAliveSeconds = 30;
  config.linkTimeoutMs = 60000;   // nothing from the broker for a minute: reconnect
  config.offlineRestartMs = 0;    // never restart for being offline
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, config);
  timer.setInterval(2000, [] { IoTAPS.virtualWrite("job_running", jobRunning()); });
}

void loop() {
  IoTAPS.run();
  timer.run();
}
