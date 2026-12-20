// IoTAPS Energy Monitor 1.0 for Line 1 motor: an ESP32 on the IoTAPS Arduino library.
// Board: any ESP32 (Arduino core 2.x or 3.x).
// Libraries: IoTAPS (1.0 or newer), "MQTT" by Joel Gaehwiler (2.5 or newer),
// "ArduinoJson" by Benoit Blanchon (7.x).
//
// Virtual pins, as the "Industrial Energy Monitor" dashboard shows them:
//   V0 device name    V1 temperature (°C)   V2 humidity (%)    V3 voltage (V)
//   V4 current (A)    V5 power (W)          V6 energy (kWh)
//   V10 motor on/off  V11 speed (%)         V12 temperature setpoint (°C)
//   V20 machine running   V21 fault   V22 fault message   V30 terminal
//
// The readings are SIMULATED until you connect sensors: replace the code marked SENSOR in
// readSensors(). Wire the outputs only through a relay module or motor driver rated for
// your load; never drive mains from a GPIO pin.
//
// The broker certificate is always verified. This file contains the device secret:
// do not share it or commit it to version control.
#include <IoTAPS.h>

// Wi-Fi, filled in by the IoTAPS wizard in your browser. IoTAPS never receives these.
const char WIFI_SSID[] = "your-wifi";
const char WIFI_PASSWORD[] = "your-wifi-password";

// IoTAPS device connection.
const char DEVICE_NAME[] = "Line 1 motor";
const char MQTT_HOST[] = "mqtt.iotaps.com";
const uint16_t MQTT_PORT = 8883;
const char CLIENT_ID[] = "your-device-id";  // must equal the device id
const char MQTT_USERNAME[] = "your-credential-id";
const char MQTT_PASSWORD[] = "your-credential-secret";
const char TOPIC[] = "v1/your-organization/your-project/your-device-id/telemetry";

// Root certificate(s) that issued the broker's certificate.
const char ROOT_CA[] = R"PEM(
-----BEGIN CERTIFICATE-----
...
-----END CERTIFICATE-----
)PEM";

const char FIRMWARE[] = "iotaps-energy-monitor 1.0.0";

// Outputs.
const int MOTOR_RELAY_PIN = 26;  // relay or contactor driver: HIGH runs the motor
const int MOTOR_PWM_PIN = 25;    // speed to the motor driver, 0-255; held at 0 while the motor is off
const int STATUS_LED_PIN = 2;    // the blue LED on the Dev Kit V1, switched by led_on

const unsigned long READ_INTERVAL_MS = 2000;
// A fault trips above these and clears only below the second value (hysteresis), so a
// reading that hovers at the limit does not toggle it.
const float OVER_TEMPERATURE_C = 70.0;
const float TEMPERATURE_CLEAR_C = 65.0;
const float OVER_CURRENT_A = 25.0;
const float CURRENT_CLEAR_A = 22.0;
// The motor counts as running when it draws more than this.
const float RUNNING_CURRENT_A = 1.0;
// Above the setpoint the drive is limited to this speed.
const int DERATED_SPEED_PERCENT = 50;

struct Readings {
  float temperatureC;
  float humidityPercent;
  float voltageV;
  float currentA;
};

// Commands are kept by IoTAPS per key: after a restart the board receives the last motor,
// speed and setpoint values again and resumes where the dashboard left it. A tripped fault
// always switches the motor off, and it stays off until someone switches it on again.
bool motorOn = false;
int speedPercent = 0;
float setpointC = 45.0;
double energyKwh = 0;  // since start-up; keep it in flash (Preferences) for a real meter
bool faultActive = false;
String faultMessage = "";
float simulatedTemperatureC = 24.0;
float testHeatC = 0;  // "test fault" in the terminal heats the simulation up
unsigned long lastReadMs = 0;

IoTAPSTimer timer;

int effectiveSpeed(float temperatureC) {
  if (!motorOn) return 0;
  return temperatureC > setpointC ? min(speedPercent, DERATED_SPEED_PERCENT) : speedPercent;
}

void applyOutputs(float temperatureC) {
  digitalWrite(MOTOR_RELAY_PIN, motorOn ? HIGH : LOW);
  analogWrite(MOTOR_PWM_PIN, map(effectiveSpeed(temperatureC), 0, 100, 0, 255));
}

void setMotor(bool on) {
  motorOn = on;
  applyOutputs(simulatedTemperatureC);
  IoTAPS.virtualWrite(V10, motorOn ? 1 : 0);  // the Motor switch settles on what the board did
}

Readings readSensors() {
  Readings r;
  float seconds = millis() / 1000.0;
  // SENSOR: voltage and current. A PZEM-004T v3 (UART, Modbus) or an SCT-013 clamp with a
  // ZMPT101B on two ADC pins (EmonLib) gives real RMS values here.
  r.voltageV = 230.0 + 4.0 * sin(seconds / 37.0) + random(-10, 11) / 10.0;
  float load = motorOn ? 2.0 + 12.0 * effectiveSpeed(simulatedTemperatureC) / 100.0 : 0.3;
  r.currentA = max(0.0f, load + random(-5, 6) / 100.0f);
  // SENSOR: temperature and humidity. A DHT22, SHT31 or BME280 goes here.
  float target = 24.0 + 3.0 * r.currentA + testHeatC;
  simulatedTemperatureC += (target - simulatedTemperatureC) * 0.05;
  r.temperatureC = simulatedTemperatureC;
  r.humidityPercent = 45.0 + 10.0 * sin(seconds / 600.0);
  return r;
}

void tripFault(const String &message) {
  faultActive = true;
  faultMessage = message;
  IoTAPS.terminal.println("FAULT: " + message);
  if (motorOn) setMotor(false);  // interlock: a fault always stops the motor
}

void checkFault(const Readings &r) {
  if (!faultActive) {
    if (r.temperatureC > OVER_TEMPERATURE_C) {
      tripFault("Over temperature " + String(r.temperatureC, 1) + " °C");
    } else if (r.currentA > OVER_CURRENT_A) {
      tripFault("Over current " + String(r.currentA, 2) + " A");
    }
  } else if (r.temperatureC < TEMPERATURE_CLEAR_C && r.currentA < CURRENT_CLEAR_A) {
    faultActive = false;
    faultMessage = "";
    IoTAPS.terminal.println("Fault cleared. Switch the motor on again when ready.");
  }
}

void sendReadings() {
  unsigned long now = millis();
  Readings r = readSensors();
  float powerW = r.voltageV * r.currentA;  // active power at power factor 1; a meter reports the real one
  if (lastReadMs != 0) energyKwh += powerW * ((now - lastReadMs) / 3600000.0) / 1000.0;
  lastReadMs = now;
  if (testHeatC > 0) testHeatC = max(0.0f, testHeatC - 0.5f);  // the test heat fades within a minute or two

  checkFault(r);
  applyOutputs(r.temperatureC);

  IoTAPS.virtualWrite(V1, r.temperatureC);
  IoTAPS.virtualWrite(V2, r.humidityPercent);
  IoTAPS.virtualWrite(V3, r.voltageV);
  IoTAPS.virtualWrite(V4, r.currentA);
  IoTAPS.virtualWrite(V5, powerW);
  IoTAPS.virtualWrite(V6, energyKwh);
  IoTAPS.virtualWrite(V20, motorOn && r.currentA > RUNNING_CURRENT_A ? 1 : 0);
  IoTAPS.virtualWrite(V21, faultActive ? 1 : 0);
  IoTAPS.virtualWrite(V22, faultMessage);
}

void printStatus() {
  IoTAPS.terminal.printf("Motor %s at %d%% (drive %d%%), setpoint %.1f °C\n", motorOn ? "on" : "off", speedPercent,
                         effectiveSpeed(simulatedTemperatureC), setpointC);
  IoTAPS.terminal.printf("Energy %.3f kWh, fault: %s\n", energyKwh, faultActive ? faultMessage.c_str() : "none");
}

// The Motor switch (0 or 1).
IOTAPS_WRITE(V10) {
  bool wanted = param.asInt() != 0;
  if (wanted && faultActive) {
    IoTAPS.terminal.println("The motor stays off until the fault clears: " + faultMessage);
    wanted = false;
  }
  setMotor(wanted);
}

// The Speed slider (0-100 %).
IOTAPS_WRITE(V11) {
  speedPercent = constrain(param.asInt(), 0, 100);
  applyOutputs(simulatedTemperatureC);
  IoTAPS.virtualWrite(V11, speedPercent);
}

// The temperature setpoint (0-80 °C): above it the drive runs at DERATED_SPEED_PERCENT at most.
IOTAPS_WRITE(V12) {
  setpointC = constrain(param.asFloat(), 0.0f, 80.0f);
  applyOutputs(simulatedTemperatureC);
  IoTAPS.virtualWrite(V12, setpointC);
}

// The built-in LED. The library applies the pin when ledPin is set; this reports the command.
IOTAPS_WRITE(led_on) {
  IoTAPS.virtualWrite("led_on", param.asBool());
}

// A line typed in the Terminal widget.
IOTAPS_WRITE(V30) {
  String line = param.asStr();
  line.trim();
  line.toLowerCase();
  if (line == "help") {
    IoTAPS.terminal.println("Commands: status, motor on, motor off, reset energy, test fault");
  } else if (line == "status") {
    printStatus();
  } else if (line == "motor on" || line == "motor off") {
    if (line == "motor on" && faultActive) {
      IoTAPS.terminal.println("The motor stays off until the fault clears: " + faultMessage);
    } else {
      setMotor(line == "motor on");
      IoTAPS.terminal.println(motorOn ? "Motor on" : "Motor off");
    }
  } else if (line == "reset energy") {
    energyKwh = 0;
    IoTAPS.virtualWrite(V6, energyKwh);
    IoTAPS.terminal.println("Energy counter reset");
  } else if (line == "test fault") {
    testHeatC = 60;
    IoTAPS.terminal.println("Simulated heat-up: the over-temperature fault trips in a few seconds");
  } else if (line.length() > 0) {
    IoTAPS.terminal.println("Unknown command: " + line + " (type help)");
  }
}

// After every connection: the name, and the state the dashboard should show.
IOTAPS_CONNECTED() {
  IoTAPS.virtualWrite(V0, IoTAPS.deviceName());
  IoTAPS.virtualWrite(V21, faultActive ? 1 : 0);
  IoTAPS.virtualWrite(V22, faultMessage);
  IoTAPS.terminal.println("Energy monitor connected. Type help.");
}

void setup() {
  Serial.begin(115200);
  pinMode(MOTOR_RELAY_PIN, OUTPUT);
  pinMode(MOTOR_PWM_PIN, OUTPUT);
  applyOutputs(simulatedTemperatureC);  // everything off until IoTAPS says otherwise

  IoTAPSConfig config;
  config.deviceName = DEVICE_NAME;
  config.host = MQTT_HOST;
  config.port = MQTT_PORT;
  config.clientId = CLIENT_ID;
  config.username = MQTT_USERNAME;
  config.password = MQTT_PASSWORD;
  config.topic = TOPIC;
  config.rootCa = ROOT_CA;
  config.firmware = FIRMWARE;
  // The library publishes uptime_s, free_heap_bytes, wifi_rssi_dbm and wifi_signal_pct.
  // The built-in LED follows the led_on command.
  config.ledPin = STATUS_LED_PIN;
  IoTAPS.terminal.attach(V30);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, config);

  timer.setInterval(READ_INTERVAL_MS, sendReadings);
}

void loop() {
  IoTAPS.run();
  timer.run();
}
