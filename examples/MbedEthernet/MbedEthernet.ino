// IoTAPS over the Ethernet of a Portenta H7 (Vision Shield Ethernet or a Breakout) or an Opta.
// The device ID and the secret from the device's Connect tab are all it needs; the network runs
// in its own Mbed OS thread, so loop() never waits for it.
#define IOTAPS_STATUS_LED -1  // this sketch drives the board's LED itself (V10): no status LED
#include <IoTAPS.h>
#include <IoTAPSMbedEthernet.h>
const char DEVICE_ID[] = "dev_7k2m9qx4hp";        // Connect tab: Device ID
const char DEVICE_SECRET[] = "paste-the-secret";  // Connect tab: Secret
IoTAPSMbedEthernet ethernet;
IoTAPSTimer timer;
IOTAPS_WRITE(V10) {
  digitalWrite(LED_BUILTIN, param.asInt() ? HIGH : LOW);
  IoTAPS.virtualWrite(V10, param.asInt());
}
void setup() {
  Serial.begin(115200);
  pinMode(LED_BUILTIN, OUTPUT);
  IoTAPS.begin(ethernet, DEVICE_ID, DEVICE_SECRET);
  timer.setInterval(60000, [] { IoTAPS.virtualWrite(V1, analogRead(A0)); });
}
void loop() {
  IoTAPS.run();
  timer.run();
}
