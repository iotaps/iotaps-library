// IoTAPS Library v1: events, widget properties, metadata, local time and viewers.
//
// The device type (Device types in the console) declares:
// - Events: door_open ("Door open", Warning, Notify) and low_battery ("Low battery", Info);
// - Metadata: serial (text, "ask when adding a device");
// - Datastreams: V1 (the door contact, integer 0/1) and V10 (a switch, integer 0/1, writable).
//
// The door opening logs "door_open" (the device's Timeline; Notify rings the bell) and closing
// resolves it. The switch is renamed from the sketch, its labels follow what it does, and while
// nobody watches the device on a dashboard the board sends the door every minute only.
#define IOTAPS_FIRMWARE      "device-events 1.0.0"
#define IOTAPS_TEMPLATE_ID   "tpl_7k2m9qx4hp"      // Connect tab: Device type ID
#define IOTAPS_DEVICE_ID     "dev_7k2m9qx4hp"      // Connect tab: Device ID
#define IOTAPS_DEVICE_SECRET "paste-the-secret"    // Connect tab: Device key
#include <IoTAPS.h>
#define WIFI_SSID     "your-wifi"
#define WIFI_PASSWORD "your-wifi-password"
#define DOOR_PIN  4
#define RELAY_PIN 5
static bool doorWasOpen = false;
static bool watched = false;
IOTAPS_CONNECTED() {
  IoTAPS.setProperty(V10, "label", "Cabinet fan");
  IoTAPS.setProperty(V10, "on_label", "Running");
  IoTAPS.setProperty(V10, "off_label", "Stopped");
}
IOTAPS_WRITE(V10) {
  digitalWrite(RELAY_PIN, param.asInt() ? HIGH : LOW);
  IoTAPS.virtualWrite(V10, param.asInt());
  IoTAPS.setProperty(V10, "color", param.asInt() ? "green" : "slate");
}
// The device's serial number, from its Settings tab (or what Add device asked).
IOTAPS_METADATA(serial) {
  Serial.print("Serial number: ");
  Serial.println(param.asString());
}
IOTAPS_VIEWER_CONNECTED() { watched = true; }
IOTAPS_VIEWER_DISCONNECTED() { watched = false; }
void printLocalTime() {
  IoTAPSLocalTime now = IoTAPS.localTime();
  if (!now.valid) return;
  char line[64];
  snprintf(line, sizeof(line), "%04d-%02d-%02d %02d:%02d (%s)", now.year, now.month, now.day, now.hour, now.minute,
           IoTAPS.timeZone().c_str());
  Serial.println(line);
}
void setup() {
  Serial.begin(115200);
  pinMode(DOOR_PIN, INPUT_PULLUP);
  pinMode(RELAY_PIN, OUTPUT);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD);
}
void loop() {
  IoTAPS.run();
  bool open = digitalRead(DOOR_PIN) == HIGH;
  if (open != doorWasOpen) {
    doorWasOpen = open;
    if (open) {
      IoTAPS.logEvent("door_open", "Cabinet door");
    } else {
      IoTAPS.resolveEvent("door_open");
    }
    IoTAPS.virtualWriteNow(V1, open ? 1 : 0);
  }
  // Fast while someone watches, once a minute otherwise.
  IOTAPS_EVERY_N_SECONDS(5) {
    if (watched) IoTAPS.virtualWrite(V1, open ? 1 : 0);
  }
  IOTAPS_EVERY_N_MINUTES(1) {
    IoTAPS.virtualWrite(V1, open ? 1 : 0);
    printLocalTime();
  }
}
