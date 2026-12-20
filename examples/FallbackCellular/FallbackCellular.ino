// Wi-Fi first, a SIM7600 LTE modem ("TinyGSM") when the Wi-Fi is gone. After a minute without
// Wi-Fi (or without reaching IoTAPS) the board moves to the modem; it tries the Wi-Fi again every
// 5 minutes and goes back as soon as it is there, which saves the data plan
// (config.failoverMs, config.failbackMs). Wiring here: an ESP32 with the modem on Serial1,
// RX 26 / TX 27.
#define TINY_GSM_MODEM_SIM7600
#include <TinyGsmClient.h>
#include <IoTAPS.h>
#include <IoTAPSCellular.h>
const char WIFI_SSID[] = "your-wifi";
const char WIFI_PASSWORD[] = "your-wifi-password";
const char DEVICE_ID[] = "dev_7k2m9qx4hp";        // Connect tab: Device ID
const char DEVICE_SECRET[] = "paste-the-secret";  // Connect tab: Secret
TinyGsm modem(Serial1);
IoTAPSCellular cellular(modem, "internet");  // your operator's APN
IoTAPSTimer timer;
IOTAPS_WRITE(V10) { IoTAPS.virtualWrite(V10, param.asInt()); }
void setup() {
  Serial.begin(115200);
  Serial1.begin(115200, SERIAL_8N1, 26, 27);
  IoTAPSConfig config;
  config.deviceId = DEVICE_ID;
  config.secret = DEVICE_SECRET;
  config.failbackMs = 10UL * 60UL * 1000UL;  // try the Wi-Fi again every 10 minutes
  IoTAPS.addNetwork(IoTAPS.wifi()).addNetwork(cellular);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, config);
  timer.setInterval(60000, [] { IoTAPS.virtualWrite(V1, temperatureRead()); });
}
void loop() {
  IoTAPS.run();
  timer.run();
}
