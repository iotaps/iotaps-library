// Wi-Fi first, the ESP32's own Ethernet (LAN8720: WT32-ETH01, Olimex ESP32-POE) when the Wi-Fi
// is gone. After a minute without Wi-Fi (or without reaching IoTAPS) the board moves to Ethernet;
// it tries the Wi-Fi again every 5 minutes and goes back as soon as it is there
// (config.failoverMs, config.failbackMs). Arduino core for ESP32 3.x.
#include <IoTAPS.h>
#include <IoTAPSEsp32Ethernet.h>
const char WIFI_SSID[] = "your-wifi";
const char WIFI_PASSWORD[] = "your-wifi-password";
const char DEVICE_ID[] = "dev_7k2m9qx4hp";        // Connect tab: Device ID
const char DEVICE_SECRET[] = "paste-the-secret";  // Connect tab: Secret
IoTAPSEsp32Ethernet ethernet;
IoTAPSTimer timer;
IOTAPS_WRITE(V10) { IoTAPS.virtualWrite(V10, param.asInt()); }
void setup() {
  Serial.begin(115200);
  // The PHY of your board: WT32-ETH01 is ETH.begin(ETH_PHY_LAN8720, 1, 23, 18, 16, ETH_CLOCK_GPIO0_IN).
  ETH.begin();
  IoTAPS.addNetwork(IoTAPS.wifi()).addNetwork(ethernet);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, DEVICE_ID, DEVICE_SECRET);
  timer.setInterval(60000, [] { IoTAPS.virtualWrite(V1, temperatureRead()); });
}
void loop() {
  IoTAPS.run();  // never waits for the network, on either of them
  timer.run();
}
