// IoTAPS on Linux or a Raspberry Pi: the same sketch API as on a board. Built by
// `make -C linux` into linux/build/iotaps-hello.
//
// The connection comes from the environment, so no secret is compiled in. IoTAPS Library v1:
//   IOTAPS_DEVICE_ID IOTAPS_SECRET   (host, port and roots from Defaults.h; IOTAPS_HOST,
//                                     IOTAPS_PORT and IOTAPS_ROOT_CA override them)
// or explicit broker credentials (or $IOTAPS_STATE_DIR/iotaps-connection.json when both are empty):
//   IOTAPS_HOST IOTAPS_PORT IOTAPS_CLIENT_ID IOTAPS_USERNAME IOTAPS_PASSWORD IOTAPS_TOPIC
//   IOTAPS_ROOT_CA (a PEM file)
// It sends V1 (a counter) every 5 seconds and the system load as load_1m, and answers V10.
#include <IoTAPS.h>

#include <fstream>
#include <sstream>
#include <string>

static std::string env(const char *name, const char *fallback = "") {
  const char *value = getenv(name);
  return value != nullptr ? value : fallback;
}

static std::string host, clientId, username, password, topic, rootCa, deviceId, secret;
IoTAPSTimer timer;
long counter = 0;

IOTAPS_WRITE(V10) {
  printf("V10 = %s\n", param.asStr());
  IoTAPS.virtualWrite(V10, param.asInt());
}

IOTAPS_CONNECTED() { IoTAPS.virtualWrite("hello", String("hello from Linux")); }

void setup() {
  deviceId = env("IOTAPS_DEVICE_ID");
  secret = env("IOTAPS_SECRET");
  host = env("IOTAPS_HOST", deviceId.empty() ? "mqtt.iotaps.com" : "");
  clientId = env("IOTAPS_CLIENT_ID");
  username = env("IOTAPS_USERNAME");
  password = env("IOTAPS_PASSWORD");
  topic = env("IOTAPS_TOPIC");
  std::ifstream ca(env("IOTAPS_ROOT_CA", deviceId.empty() ? "root-ca.pem" : ""));
  std::stringstream text;
  text << ca.rdbuf();
  rootCa = text.str();

  IoTAPSConfig config;
  config.deviceName = "Linux demo";
  config.host = host.c_str();
  config.port = (uint16_t)atoi(env("IOTAPS_PORT", deviceId.empty() ? "8883" : "0").c_str());
  config.deviceId = deviceId.c_str();
  config.secret = secret.c_str();
  config.clientId = clientId.c_str();
  config.username = username.c_str();
  config.password = password.c_str();
  config.topic = topic.c_str();
  config.rootCa = rootCa.c_str();
  config.firmware = "iotaps-linux-hello 1.0";
  config.heartbeatSeconds = (uint16_t)atoi(env("IOTAPS_HEARTBEAT_S", "120").c_str());
  config.keepAliveSeconds = (uint16_t)atoi(env("IOTAPS_KEEPALIVE_S", "15").c_str());
  config.replyTimeoutMs = (unsigned long)atol(env("IOTAPS_REPLY_TIMEOUT_MS", "10000").c_str());
  config.offlineRestartMs = 0;  // a service: never exit for being offline
  IoTAPS.begin(nullptr, nullptr, config);
  timer.setInterval(1000, [] { printf("loop alive %lu\n", millis() / 1000); });
  timer.setInterval(5000, [] {
    IoTAPS.virtualWrite(V1, ++counter);
    double load[1];
    if (getloadavg(load, 1) == 1) IoTAPS.virtualWrite("load_1m", load[0]);
  });
}

void loop() {
  IoTAPS.run();
  timer.run();
}
