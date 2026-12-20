#include "LinuxClients.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

namespace iotaps {
namespace linux_net {

namespace {

bool waitFd(int fd, short events, unsigned long ms) {
  struct pollfd p = {fd, events, 0};
  return poll(&p, 1, (int)ms) > 0 && (p.revents & (events | POLLHUP | POLLERR));
}

// A non-blocking connect to the first address that answers within the timeout.
int openSocket(const char *host, uint16_t port, unsigned long timeoutMs) {
  static bool ignoredPipe = false;
  if (!ignoredPipe) {
    signal(SIGPIPE, SIG_IGN);  // a closed peer must not end the program
    ignoredPipe = true;
  }
  struct addrinfo hints = {}, *found = nullptr;
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  char service[8];
  snprintf(service, sizeof(service), "%u", port);
  if (getaddrinfo(host, service, &hints, &found) != 0) return -1;
  int fd = -1;
  for (struct addrinfo *a = found; a != nullptr && fd < 0; a = a->ai_next) {
    int s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (s < 0) continue;
    fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
    int r = ::connect(s, a->ai_addr, a->ai_addrlen);
    if (r != 0 && errno == EINPROGRESS && waitFd(s, POLLOUT, timeoutMs)) {
      int error = 0;
      socklen_t length = sizeof(error);
      getsockopt(s, SOL_SOCKET, SO_ERROR, &error, &length);
      r = error == 0 ? 0 : -1;
    }
    if (r == 0) {
      int one = 1;
      setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
      fd = s;
    } else {
      close(s);
    }
  }
  freeaddrinfo(found);
  return fd;
}

}  // namespace

// -- TcpClient --------------------------------------------------------------------------------

int TcpClient::connectSocket(const char *host, uint16_t port) {
  stop();
  fd_ = openSocket(host, port, connectTimeoutMs_);
  eof_ = false;
  return fd_ >= 0 ? 1 : 0;
}

int TcpClient::connect(const char *host, uint16_t port) { return connectSocket(host, port); }

int TcpClient::connect(IPAddress ip, uint16_t port) { return connectSocket(ip.toString().c_str(), port); }

size_t TcpClient::write(const uint8_t *buffer, size_t size) {
  size_t sent = 0;
  unsigned long started = millis();
  while (fd_ >= 0 && sent < size && millis() - started < connectTimeoutMs_) {
    ssize_t n = ::send(fd_, buffer + sent, size - sent, MSG_NOSIGNAL);
    if (n > 0) {
      sent += (size_t)n;
    } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      waitFd(fd_, POLLOUT, 100);
    } else {
      stop();
      break;
    }
  }
  return sent;
}

int TcpClient::available() {
  if (fd_ < 0) return 0;
  if (peeked_ >= 0) return 1;
  int count = 0;
  struct pollfd p = {fd_, POLLIN, 0};
  if (poll(&p, 1, 0) > 0) {
    uint8_t c;
    ssize_t n = recv(fd_, &c, 1, MSG_PEEK | MSG_DONTWAIT);
    if (n == 0) eof_ = true;
    if (n > 0) count = 1;
  }
  return count;
}

int TcpClient::read() {
  uint8_t c;
  return read(&c, 1) == 1 ? c : -1;
}

int TcpClient::read(uint8_t *buffer, size_t size) {
  if (fd_ < 0 || size == 0) return -1;
  size_t got = 0;
  if (peeked_ >= 0) {
    buffer[got++] = (uint8_t)peeked_;
    peeked_ = -1;
  }
  if (got < size) {
    ssize_t n = recv(fd_, buffer + got, size - got, MSG_DONTWAIT);
    if (n > 0) got += (size_t)n;
    if (n == 0) eof_ = true;
  }
  return got > 0 ? (int)got : -1;
}

int TcpClient::peek() {
  if (peeked_ < 0) {
    uint8_t c;
    if (fd_ >= 0 && recv(fd_, &c, 1, MSG_DONTWAIT) == 1) peeked_ = c;
  }
  return peeked_;
}

void TcpClient::stop() {
  if (fd_ >= 0) close(fd_);
  fd_ = -1;
  peeked_ = -1;
}

uint8_t TcpClient::connected() {
  if (fd_ < 0) return 0;
  available();
  return eof_ && peeked_ < 0 ? 0 : 1;
}

// -- TlsClient --------------------------------------------------------------------------------

TlsClient::~TlsClient() {
  stop();
  if (ctx_ != nullptr) SSL_CTX_free(ctx_);
}

bool TlsClient::trust(const char *pem) {
  if (ctx_ != nullptr) SSL_CTX_free(ctx_);
  ctx_ = SSL_CTX_new(TLS_client_method());
  if (ctx_ == nullptr || pem == nullptr) return false;
  SSL_CTX_set_min_proto_version(ctx_, TLS1_2_VERSION);
  SSL_CTX_set_verify(ctx_, SSL_VERIFY_PEER, nullptr);
  X509_STORE *store = SSL_CTX_get_cert_store(ctx_);
  BIO *bio = BIO_new_mem_buf(pem, -1);
  int added = 0;
  while (X509 *cert = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr)) {
    if (X509_STORE_add_cert(store, cert) == 1) added++;
    X509_free(cert);
  }
  BIO_free(bio);
  ERR_clear_error();
  return added > 0;
}

int TlsClient::connect(IPAddress ip, uint16_t port) { return connect(ip.toString().c_str(), port); }

int TlsClient::connect(const char *host, uint16_t port) {
  stop();
  lastError_ = 0;
  lastErrorText_.clear();
  if (ctx_ == nullptr) {
    lastError_ = 1;
    lastErrorText_ = "no root certificate";
    return 0;
  }
  fd_ = openSocket(host, port, connectTimeoutMs_);
  if (fd_ < 0) {
    lastError_ = -1;
    lastErrorText_ = "no answer";
    return 0;
  }
  ssl_ = SSL_new(ctx_);
  SSL_set_fd(ssl_, fd_);
  SSL_set_tlsext_host_name(ssl_, host);  // SNI
  // The certificate must name the host (or its IP address).
  X509_VERIFY_PARAM *param = SSL_get0_param(ssl_);
  struct in6_addr ip6;
  struct in_addr ip4;
  if (inet_pton(AF_INET, host, &ip4) == 1 || inet_pton(AF_INET6, host, &ip6) == 1) {
    X509_VERIFY_PARAM_set1_ip_asc(param, host);
  } else {
    X509_VERIFY_PARAM_set1_host(param, host, 0);
  }
  unsigned long started = millis();
  while (true) {
    int r = SSL_connect(ssl_);
    if (r == 1) break;
    int error = SSL_get_error(ssl_, r);
    unsigned long spent = millis() - started;
    if ((error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE) && spent < handshakeTimeoutMs_) {
      waitFd(fd_, error == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, 100);
      continue;
    }
    long verify = SSL_get_verify_result(ssl_);
    lastError_ = verify != X509_V_OK ? (int)verify : (spent >= handshakeTimeoutMs_ ? -1 : 2);
    lastErrorText_ = verify != X509_V_OK ? X509_verify_cert_error_string(verify)
                                         : (spent >= handshakeTimeoutMs_ ? "handshake timeout" : "handshake failed");
    ERR_clear_error();
    stop();
    return 0;
  }
  closed_ = false;
  return 1;
}

size_t TlsClient::write(const uint8_t *buffer, size_t size) {
  if (ssl_ == nullptr) return 0;
  size_t sent = 0;
  unsigned long started = millis();
  while (sent < size && millis() - started < connectTimeoutMs_) {
    int n = SSL_write(ssl_, buffer + sent, (int)(size - sent));
    if (n > 0) {
      sent += (size_t)n;
      continue;
    }
    int error = SSL_get_error(ssl_, n);
    if (error == SSL_ERROR_WANT_WRITE || error == SSL_ERROR_WANT_READ) {
      waitFd(fd_, error == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, 100);
      continue;
    }
    closed_ = true;
    break;
  }
  return sent;
}

int TlsClient::available() {
  if (ssl_ == nullptr || closed_) return 0;
  if (peeked_ >= 0) return 1 + SSL_pending(ssl_);
  int pending = SSL_pending(ssl_);
  if (pending > 0) return pending;
  if (!waitFd(fd_, POLLIN, 0)) return 0;
  uint8_t c;
  int n = SSL_read(ssl_, &c, 1);
  if (n == 1) {
    peeked_ = c;
    return 1 + SSL_pending(ssl_);
  }
  int error = SSL_get_error(ssl_, n);
  if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) closed_ = true;
  return 0;
}

int TlsClient::read() {
  uint8_t c;
  return read(&c, 1) == 1 ? c : -1;
}

int TlsClient::read(uint8_t *buffer, size_t size) {
  if (ssl_ == nullptr || size == 0) return -1;
  size_t got = 0;
  if (peeked_ >= 0) {
    buffer[got++] = (uint8_t)peeked_;
    peeked_ = -1;
  }
  while (got < size && !closed_ && (SSL_pending(ssl_) > 0 || waitFd(fd_, POLLIN, 0))) {
    int n = SSL_read(ssl_, buffer + got, (int)(size - got));
    if (n > 0) {
      got += (size_t)n;
      continue;
    }
    int error = SSL_get_error(ssl_, n);
    if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) closed_ = true;
    break;
  }
  return got > 0 ? (int)got : -1;
}

int TlsClient::peek() {
  if (peeked_ < 0 && available() > 0 && peeked_ < 0) {
    uint8_t c;
    if (read(&c, 1) == 1) peeked_ = c;
  }
  return peeked_;
}

void TlsClient::stop() {
  if (ssl_ != nullptr) {
    if (!closed_) SSL_shutdown(ssl_);
    SSL_free(ssl_);
    ssl_ = nullptr;
  }
  if (fd_ >= 0) close(fd_);
  fd_ = -1;
  peeked_ = -1;
  closed_ = true;
}

uint8_t TlsClient::connected() {
  if (ssl_ == nullptr) return 0;
  if (!closed_) available();
  return closed_ && peeked_ < 0 && SSL_pending(ssl_) == 0 ? 0 : 1;
}

int TlsClient::lastError(char *text, size_t size) {
  if (size > 0) snprintf(text, size, "%s", lastErrorText_.c_str());
  return lastError_;
}

}  // namespace linux_net
}  // namespace iotaps
