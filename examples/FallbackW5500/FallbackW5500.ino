// Wi-Fi first, a W5500 Ethernet module when the Wi-Fi is gone (ESP32; the "Ethernet" and
// "SSLClient" libraries). After a minute without Wi-Fi (or without reaching IoTAPS) the board
// moves to Ethernet; it tries the Wi-Fi again every 5 minutes and goes back as soon as it is
// there (config.failoverMs, config.failbackMs).
#include <IoTAPS.h>
#include <IoTAPSEthernet.h>
const char WIFI_SSID[] = "your-wifi";
const char WIFI_PASSWORD[] = "your-wifi-password";
const char DEVICE_ID[] = "dev_7k2m9qx4hp";        // Connect tab: Device ID
const char DEVICE_SECRET[] = "paste-the-secret";  // Connect tab: Secret
byte mac[] = {0x02, 0x10, 0x20, 0x30, 0x40, 0x50};  // locally administered: unique on your network
IoTAPSEthernet ethernet(mac, 5);                     // CS pin of the W5500
IoTAPSTimer timer;
IOTAPS_WRITE(V10) { IoTAPS.virtualWrite(V10, param.asInt()); }
void setup() {
  Serial.begin(115200);
  IoTAPS.addNetwork(IoTAPS.wifi()).addNetwork(ethernet);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, DEVICE_ID, DEVICE_SECRET);
  timer.setInterval(60000, [] { IoTAPS.virtualWrite(V1, millis() / 1000); });  // read your sensor there
}
void loop() {
  IoTAPS.run();
  timer.run();
}
