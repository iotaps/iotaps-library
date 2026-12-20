// Network clients for Linux (Raspberry Pi, any Linux computer, the IoTAPS gateway): a plain TCP
// client over POSIX sockets and a TLS client over OpenSSL that verifies the broker's
// certificate chain and host name against the root certificate(s) given.
#pragma once

#include <Arduino.h>

#include <string>

typedef struct ssl_st SSL;
typedef struct ssl_ctx_st SSL_CTX;

namespace iotaps {
namespace linux_net {

// A TCP connection; every wait is bounded by the timeout (connect, write).
class TcpClient : public Client {
 public:
  ~TcpClient() override { stop(); }
  int connect(IPAddress ip, uint16_t port) override;
  int connect(const char *host, uint16_t port) override;
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *buffer, size_t size) override;
  using Print::write;
  int available() override;
  int read() override;
  int read(uint8_t *buffer, size_t size) override;
  int peek() override;
  void flush() override {}
  void stop() override;
  uint8_t connected() override;
  operator bool() override { return fd_ >= 0; }
  void setConnectTimeout(unsigned long ms) { connectTimeoutMs_ = ms; }
  int fd() const { return fd_; }
  // Takes over a connected socket (the TLS client uses this).
  int connectSocket(const char *host, uint16_t port);

 protected:
  int fd_ = -1;
  int peeked_ = -1;
  bool eof_ = false;
  unsigned long connectTimeoutMs_ = 10000;
};

class TlsClient : public Client {
 public:
  ~TlsClient() override;
  // The root certificate(s) the broker's chain must lead to; false when none could be read.
  bool trust(const char *pem);
  int connect(IPAddress ip, uint16_t port) override;
  int connect(const char *host, uint16_t port) override;
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *buffer, size_t size) override;
  using Print::write;
  int available() override;
  int read() override;
  int read(uint8_t *buffer, size_t size) override;
  int peek() override;
  void flush() override {}
  void stop() override;
  uint8_t connected() override;
  operator bool() override { return ssl_ != nullptr; }
  void setTimeouts(unsigned long connectMs, unsigned long handshakeMs) {
    if (connectMs > 0) connectTimeoutMs_ = connectMs;
    if (handshakeMs > 0) handshakeTimeoutMs_ = handshakeMs;
  }
  // Why the last connection failed: 0 none, -1 no answer, else the OpenSSL verify result.
  int lastError(char *text, size_t size);

 private:
  SSL_CTX *ctx_ = nullptr;
  SSL *ssl_ = nullptr;
  int fd_ = -1;
  int peeked_ = -1;
  bool closed_ = false;
  unsigned long connectTimeoutMs_ = 10000;
  unsigned long handshakeTimeoutMs_ = 15000;
  int lastError_ = 0;
  std::string lastErrorText_;
};

}  // namespace linux_net
}  // namespace iotaps
