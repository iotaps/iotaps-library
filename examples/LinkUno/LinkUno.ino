// IoTAPS on an Arduino Uno, Nano or Mega through the IoTAPS gateway: the board has no network
// and no TLS, so it talks over USB to iotaps-gateway on a PC or a Raspberry Pi, which holds the
// device's connection (linux/README.md, "Gateway"). The board holds no secret.
//
// It sends the reading of A0 on V1 every 2 seconds and switches the LED on pin 13 from V10.
#include <IoTAPS.h>

const int LED_PIN = 13;
IoTAPSTimer timer;

IOTAPS_WRITE(V10) {
  int on = param.asInt();
  digitalWrite(LED_PIN, on ? HIGH : LOW);
  IoTAPS.virtualWrite(V10, on);  // the dashboard's switch settles on what the board did
}

IOTAPS_CONNECTED() { IoTAPS.virtualWrite(V10, digitalRead(LED_PIN) == HIGH); }

void sendReading() { IoTAPS.virtualWrite(V1, analogRead(A0)); }

void setup() {
  Serial.begin(115200);  // the gateway's line (115200 baud by default)
  pinMode(LED_PIN, OUTPUT);
  IoTAPS.begin(Serial, "uno-link-demo 1.0");
  timer.setInterval(2000, sendReading);
}

void loop() {
  IoTAPS.run();
  timer.run();
}
