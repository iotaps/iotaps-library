// iotaps-gateway: one small board (Arduino Uno, Nano, Mega... running IoTAPSLink.h) on a serial
// port, connected to IoTAPS as one device. The gateway holds the device's connection and TLS;
// the board only speaks link protocol 1 (src/iotaps/link/LinkCodec.h, src/IoTAPSGateway.h, which
// the ESP gateway sketch examples/LinkGateway uses too).
//
//   iotaps-gateway --port /dev/ttyACM0 [--baud 115200]
//
// The connection: the IOTAPS_* environment variables of iotaps-hello. IoTAPS Library v1:
// IOTAPS_DEVICE_ID and IOTAPS_SECRET (host, port and roots from Defaults.h; IOTAPS_HOST,
// IOTAPS_PORT and IOTAPS_ROOT_CA override them). Or explicit broker variables (IOTAPS_CLIENT_ID,
// IOTAPS_USERNAME, IOTAPS_PASSWORD, IOTAPS_TOPIC), or $IOTAPS_STATE_DIR/iotaps-connection.json
// (the console's connection JSON) when all are empty. Run one gateway per board (systemd:
// linux/iotaps-gateway@.service).
//
// Presence: the device is online in IoTAPS while the board pings (every 5 s). After 15 s
// without a frame the gateway says "offline" and disconnects; the next frame connects again.
#include <IoTAPS.h>
#include <errno.h>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <string>

#include <IoTAPSGateway.h>

namespace {

std::string env(const char *name, const char *fallback = "") {
  const char *value = getenv(name);
  return value != nullptr ? value : fallback;
}

speed_t baudConstant(long baud) {
  switch (baud) {
    case 9600: return B9600;
    case 19200: return B19200;
    case 38400: return B38400;
    case 57600: return B57600;
    case 230400: return B230400;
    default: return B115200;
  }
}

int openPort(const std::string &path, long baud) {
  int fd = open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
  if (fd < 0) return -1;
  struct termios tty;
  if (tcgetattr(fd, &tty) == 0) {
    cfmakeraw(&tty);
    cfsetispeed(&tty, baudConstant(baud));
    cfsetospeed(&tty, baudConstant(baud));
    tty.c_cflag |= CLOCAL | CREAD;
    tty.c_cflag &= ~CRTSCTS;
    tcsetattr(fd, TCSANOW, &tty);
  }
  return fd;
}

// The serial port as the gateway reads and writes it (non-blocking).
class FdPort : public IoTAPSGatewayPort {
 public:
  explicit FdPort(int fd) : fd_(fd) {}
  int read() override {
    if (at_ == length_) {
      ssize_t n = ::read(fd_, buffer_, sizeof(buffer_));
      if (n <= 0) return -1;
      at_ = 0;
      length_ = (size_t)n;
    }
    return (unsigned char)buffer_[at_++];
  }
  void write(const char *bytes, size_t length) override {
    if (::write(fd_, bytes, length) < 0 && errno != EAGAIN) {
      fprintf(stderr, "Writing to the board failed: %s\n", strerror(errno));
    }
  }

 private:
  int fd_;
  char buffer_[256];
  size_t at_ = 0, length_ = 0;
};

IoTAPSGateway gateway;

}  // namespace

int main(int argc, char **argv) {
  setvbuf(stdout, nullptr, _IOLBF, 0);
  std::string path;
  long baud = 115200;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--port" && i + 1 < argc) path = argv[++i];
    else if (a == "--baud" && i + 1 < argc) baud = atol(argv[++i]);
    else {
      fprintf(stderr, "usage: %s --port /dev/ttyACM0 [--baud 115200]\n", argv[0]);
      return 2;
    }
  }
  if (path.empty()) {
    fprintf(stderr, "usage: %s --port /dev/ttyACM0 [--baud 115200]\n", argv[0]);
    return 2;
  }
  int port = openPort(path, baud);
  if (port < 0) {
    fprintf(stderr, "Cannot open %s: %s\n", path.c_str(), strerror(errno));
    return 1;
  }

  static std::string deviceId = env("IOTAPS_DEVICE_ID"), secret = env("IOTAPS_SECRET"),
                     host = env("IOTAPS_HOST", deviceId.empty() ? "mqtt.iotaps.com" : ""), clientId = env("IOTAPS_CLIENT_ID"),
                     username = env("IOTAPS_USERNAME"), password = env("IOTAPS_PASSWORD"), topic = env("IOTAPS_TOPIC"),
                     rootCa;
  std::ifstream ca(env("IOTAPS_ROOT_CA", deviceId.empty() ? "root-ca.pem" : ""));
  std::stringstream text;
  text << ca.rdbuf();
  rootCa = text.str();
  IoTAPSConfig config;
  config.deviceName = "Gateway board";
  config.host = host.c_str();
  config.port = (uint16_t)atoi(env("IOTAPS_PORT", deviceId.empty() ? "8883" : "0").c_str());
  config.deviceId = deviceId.c_str();
  config.secret = secret.c_str();
  config.clientId = clientId.c_str();
  config.username = username.c_str();
  config.password = password.c_str();
  config.topic = topic.c_str();
  config.rootCa = rootCa.c_str();
  config.firmware = "iotaps-gateway " IOTAPS_VERSION;
  config.keepAliveSeconds = (uint16_t)atoi(env("IOTAPS_KEEPALIVE_S", "15").c_str());
  config.heartbeatSeconds = (uint16_t)atoi(env("IOTAPS_HEARTBEAT_S", "120").c_str());
  config.offlineRestartMs = 0;
  static FdPort board(port);
  gateway.begin(board);  // offline until the board answers
  IoTAPS.begin(nullptr, nullptr, config);
  for (;;) {
    gateway.run();
    IoTAPS.run();
    usleep(2000);
  }
}
