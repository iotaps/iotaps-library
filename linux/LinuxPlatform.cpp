// Linux and Raspberry Pi: the board (files for the connection, restart by exit so systemd
// starts the program again) and the network (the system's, with OpenSSL).
//
// The state directory is $IOTAPS_STATE_DIR, else ./iotaps-state. There is no USB setup
// (the connection comes from IoTAPSConfig or from <state>/iotaps-connection.json, which
// iotaps-gateway and the setup instructions write) and no update over the air: Linux
// software is updated by its package manager.
#define IOTAPS_LIBRARY_SOURCE  // IoTAPS.h: this is the library, not a sketch
#include <IoTAPS.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <mutex>
#include <thread>
#include <sstream>
#include <string>

#include "LinuxClients.h"

namespace iotaps {
namespace {

std::string stateDir() {
  const char *dir = getenv("IOTAPS_STATE_DIR");
  std::string out = dir != nullptr && dir[0] != '\0' ? dir : "iotaps-state";
  mkdir(out.c_str(), 0700);
  return out;
}

bool readFile(const std::string &path, String &out) {
  std::ifstream file(path);
  if (!file) return false;
  std::stringstream text;
  text << file.rdbuf();
  out = text.str().c_str();
  return true;
}

// Written to a temporary file and renamed, readable by the owner only (it holds the secret).
bool writeFile(const std::string &path, const String &text) {
  std::string temporary = path + ".tmp";
  int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return false;
  bool ok = write(fd, text.c_str(), text.length()) == (ssize_t)text.length() && fsync(fd) == 0;
  close(fd);
  return ok && rename(temporary.c_str(), path.c_str()) == 0;
}

class FileStore : public Store {
 public:
  bool begin() override {
    dir_ = stateDir();
    return access(dir_.c_str(), W_OK) == 0;
  }
  bool loadConnection(String &json) override { return readFile(dir_ + "/iotaps-connection.json", json); }
  bool saveConnection(const String &json) override { return writeFile(dir_ + "/iotaps-connection.json", json); }
  void forgetConnection() override { unlink((dir_ + "/iotaps-connection.json").c_str()); }
  bool takeOtaOutcome(String &, String &) override { return false; }
  void saveOtaOutcome(const String &, const String &) override {}
  bool loadCommands(String &json) override { return readFile(dir_ + "/iotaps-commands.json", json); }
  bool saveCommands(const String &json) override { return writeFile(dir_ + "/iotaps-commands.json", json); }
  bool loadStats(String &json) override { return readFile(dir_ + "/iotaps-stats.json", json); }
  bool saveStats(const String &json) override { return writeFile(dir_ + "/iotaps-stats.json", json); }
  bool loadRotation(String &json) override { return readFile(dir_ + "/iotaps-rotation.json", json); }
  bool saveRotation(const String &json) override { return writeFile(dir_ + "/iotaps-rotation.json", json); }
  bool loadWifi(String &json) override { return readFile(dir_ + "/iotaps-wifi.json", json); }
  bool saveWifi(const String &json) override { return writeFile(dir_ + "/iotaps-wifi.json", json); }

 private:
  std::string dir_;
};

class LinuxPlatform : public Platform {
 public:
  const char *chip() override { return "linux"; }
  String resetReason() override { return "Process start"; }
  long freeHeap() override {
    // MemAvailable from /proc/meminfo, in bytes.
    std::ifstream meminfo("/proc/meminfo");
    std::string name;
    long kb = 0;
    while (meminfo >> name >> kb) {
      if (name == "MemAvailable:") return kb * 1024;
      meminfo.ignore(64, '\n');
    }
    return -1;
  }
  uint32_t random32() override {
    uint32_t value = 0;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
      if (read(fd, &value, sizeof(value)) != sizeof(value)) value = (uint32_t)time(nullptr);
      close(fd);
    }
    return value;
  }
  // A service manager (systemd: Restart=always) starts the program again.
  void restart() override {
    fflush(stdout);
    exit(3);
  }
  Store *store() override { return &store_; }
  bool startTask(void (*body)(void *), void *arg) override {
    std::thread(body, arg).detach();
    return true;
  }
  void lock() override { mutex_.lock(); }
  void unlock() override { mutex_.unlock(); }

 private:
  FileStore store_;
  std::recursive_mutex mutex_;
};

class LinuxNetwork : public Network {
 public:
  const char *kind() const override { return "linux"; }
  void begin() override {}
  bool step(unsigned long) override { return true; }  // the system keeps the network up
  void reset() override { tls_.stop(); }
  bool trust(const char *pem) override { return tls_.trust(pem); }
  Client &secure() override { return tls_; }
  void setTimeouts(unsigned long tcpMs, uint16_t tlsSeconds) override { tls_.setTimeouts(tcpMs, tlsSeconds * 1000UL); }
  int tlsError(char *text, size_t size) override { return tls_.lastError(text, size); }
  Client *plain() override { return &plain_; }

 private:
  linux_net::TlsClient tls_;
  linux_net::TcpClient plain_;
};

}  // namespace

Platform &platform() {
  static LinuxPlatform board;
  return board;
}

Network *defaultNetwork() {
  static LinuxNetwork network;
  return &network;
}

}  // namespace iotaps
