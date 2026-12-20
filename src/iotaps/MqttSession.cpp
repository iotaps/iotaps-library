// The MQTT session over the "MQTT" library (lwmqtt) and any Arduino Client, with every byte
// in and out timestamped for the link watchdog.
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include <MQTT.h>

#include <string.h>

#include "Ports.h"

namespace iotaps {
namespace {

// A Client that notes when bytes last arrived and left. Everything else passes through.
class WatchedClient : public Client {
 public:
  void wrap(Client &inner) { inner_ = &inner; }
  unsigned long inboundAt = 0;
  unsigned long outboundAt = 0;

  int connect(IPAddress ip, uint16_t port) override { return mark(inner_->connect(ip, port)); }
  int connect(const char *host, uint16_t port) override { return mark(inner_->connect(host, port)); }
  size_t write(uint8_t c) override { return sent(inner_->write(c)); }
  size_t write(const uint8_t *buffer, size_t size) override { return sent(inner_->write(buffer, size)); }
  int available() override { return inner_->available(); }
  int read() override {
    int c = inner_->read();
    if (c >= 0) inboundAt = millis();
    return c;
  }
  int read(uint8_t *buffer, size_t size) override {
    int got = inner_->read(buffer, size);
    if (got > 0) inboundAt = millis();
    return got;
  }
  int peek() override { return inner_->peek(); }
  void flush() override { inner_->flush(); }
  void stop() override { inner_->stop(); }
  uint8_t connected() override { return inner_->connected(); }
  operator bool() override { return (bool)*inner_; }

 private:
  int mark(int result) {
    if (result > 0) inboundAt = outboundAt = millis();
    return result;
  }
  size_t sent(size_t count) {
    if (count > 0) outboundAt = millis();
    return count;
  }
  Client *inner_ = nullptr;
};

MqttSession::MessageHandler messageHandler = nullptr;

// One late PUBACK is retried on the same TLS session. The stock MQTT client closes the
// socket on that error, and the next handshake then fails when the largest free block is
// only about 47 KB.
const int PUBLISH_ATTEMPTS = 3;

void timerSet(void *ref, uint32_t timeout) {
  auto t = (lwmqtt_arduino_timer_t *)ref;
  t->timeout = timeout;
  t->start = millis();
}

int32_t timerGet(void *ref) {
  auto t = (lwmqtt_arduino_timer_t *)ref;
  uint32_t now = millis();
  uint32_t diff = now < t->start ? UINT32_MAX - t->start + now : now - t->start;
  if (diff > t->timeout) return -(int32_t)(diff - t->timeout);
  return (int32_t)(t->timeout - diff);
}

lwmqtt_err_t netRead(void *ref, uint8_t *buffer, size_t len, size_t *read, uint32_t timeout) {
  auto n = (lwmqtt_arduino_network_t *)ref;
  uint32_t start = millis();
  *read = 0;
  while (len > 0 && (millis() - start < timeout)) {
    int got = n->client->read(buffer, len);
    if (got > 0) {
      buffer += got;
      *read += (size_t)got;
      len -= (size_t)got;
      continue;
    }
    delay(1);
    if (!n->client->connected()) return LWMQTT_NETWORK_FAILED_READ;
  }
  return *read == 0 ? LWMQTT_NETWORK_TIMEOUT : LWMQTT_SUCCESS;
}

lwmqtt_err_t netWrite(void *ref, uint8_t *buffer, size_t len, size_t *sent, uint32_t) {
  auto n = (lwmqtt_arduino_network_t *)ref;
  *sent = n->client->write(buffer, len);
  return *sent == 0 ? LWMQTT_NETWORK_FAILED_WRITE : LWMQTT_SUCCESS;
}

void onPacket(lwmqtt_client_t *, void *, lwmqtt_string_t topic, lwmqtt_message_t message) {
  if (messageHandler == nullptr) return;
  char name[256];
  size_t n = topic.len < sizeof(name) - 1 ? topic.len : sizeof(name) - 1;
  if (topic.data != nullptr && n > 0) memcpy(name, topic.data, n);
  name[n] = '\0';
  const char *payload = message.payload != nullptr ? (const char *)message.payload : "";
  messageHandler(name, payload, message.payload_len);
}

bool ackMissed(lwmqtt_err_t err) {
  return err == LWMQTT_NETWORK_TIMEOUT || err == LWMQTT_MISSING_OR_WRONG_PACKET;
}

class LwmqttSession : public MqttSession {
 public:
  explicit LwmqttSession(size_t bufferSize)
      : bufferSize_(bufferSize), readBuf_(new uint8_t[bufferSize]), writeBuf_(new uint8_t[bufferSize]) {
    lwmqtt_init(&client_, writeBuf_, bufferSize, readBuf_, bufferSize);
    lwmqtt_set_timers(&client_, &keepAliveTimer_, &commandTimer_, timerSet, timerGet);
    lwmqtt_set_network(&client_, &network_, netRead, netWrite);
    lwmqtt_set_callback(&client_, nullptr, onPacket);
  }
  ~LwmqttSession() override {
    delete[] readBuf_;
    delete[] writeBuf_;
  }

  void begin(const char *host, uint16_t port, Client &client) override {
    watched_.wrap(client);
    network_.client = &watched_;
    host_ = host;
    port_ = port;
    begun_ = true;
  }
  void setOptions(uint16_t keepAliveSeconds, unsigned long replyTimeoutMs) override {
    keepAlive_ = keepAliveSeconds;
    timeout_ = replyTimeoutMs;
  }
  void setWill(const char *topic, const char *payload, bool retained, int qos) override {
    willTopic_ = topic != nullptr ? topic : "";
    willPayload_ = payload != nullptr ? payload : "";
    willRetained_ = retained;
    willQos_ = (lwmqtt_qos_t)qos;
    hasWill_ = willTopic_.length() > 0;
  }
  void onMessage(MessageHandler handler) override { messageHandler = handler; }
  bool connect(const char *clientId, const char *username, const char *password) override {
    // A failed handshake leaves the TLS client allocated. Stop it before every try.
    // return_code is only written when a CONNACK arrives; clear the previous one so a
    // handshake that never finishes is not reported as a broker refusal.
    returnCode_ = 0;
    if (!connected()) watched_.stop();
    if (watched_.connect(host_.c_str(), port_) <= 0) {
      lastError_ = LWMQTT_NETWORK_FAILED_CONNECT;
      watched_.stop();
      connected_ = false;
      return false;
    }
    lwmqtt_connect_options_t options = lwmqtt_default_connect_options;
    options.keep_alive = keepAlive_;
    options.clean_session = true;
    options.client_id = lwmqtt_string(clientId);
    if (username != nullptr) options.username = lwmqtt_string(username);
    if (password != nullptr) options.password = lwmqtt_string(password);
    lwmqtt_will_t will;
    lwmqtt_will_t *willPtr = nullptr;
    if (hasWill_) {
      memset(&will, 0, sizeof(will));
      will.topic = lwmqtt_string(willTopic_.c_str());
      will.payload = lwmqtt_string(willPayload_.c_str());
      will.retained = willRetained_;
      will.qos = willQos_;
      willPtr = &will;
    }
    lastError_ = lwmqtt_connect(&client_, &options, willPtr, timeout_);
    // 6 is lwmqtt's "no CONNACK was decoded", not a code the broker sent. MQTT 3.1.1
    // refusals are 1 to 5, and only those are reported as a refusal.
    returnCode_ = lastError_ == LWMQTT_CONNECTION_DENIED ? (int)options.return_code : 0;
    if (lastError_ != LWMQTT_SUCCESS) {
      watched_.stop();
      connected_ = false;
      return false;
    }
    connected_ = true;
    watched_.inboundAt = millis();
    return true;
  }
  bool connected() override { return begun_ && connected_ && watched_.connected() == 1; }
  bool loop() override {
    if (!connected()) return false;
    int waiting = watched_.available();
    if (waiting > 0) {
      lastError_ = lwmqtt_yield(&client_, (size_t)waiting, timeout_);
      if (lastError_ != LWMQTT_SUCCESS && !keepAfter(lastError_)) return false;
    }
    lastError_ = lwmqtt_keep_alive(&client_, timeout_);
    if (lastError_ != LWMQTT_SUCCESS && !keepAfter(lastError_)) return false;
    return connected();
  }
  bool publish(const char *topic, const char *payload, size_t length, bool retained, int qos) override {
    if (!connected()) {
      lastError_ = LWMQTT_NETWORK_FAILED_WRITE;
      return false;
    }
    lwmqtt_message_t message = lwmqtt_default_message;
    message.payload = (uint8_t *)payload;
    message.payload_len = length;
    message.retained = retained;
    message.qos = (lwmqtt_qos_t)qos;
    lwmqtt_publish_options_t options = lwmqtt_default_publish_options;
    for (int attempt = 0; attempt < PUBLISH_ATTEMPTS; attempt++) {
      lastError_ = lwmqtt_publish(&client_, &options, lwmqtt_string(topic), message, timeout_);
      if (lastError_ == LWMQTT_SUCCESS) return true;
      if (!watched_.connected() || !ackMissed(lastError_)) break;
    }
    // The socket is still up: a missed PUBACK is not a reason to start a new handshake.
    // The caller queues the values again. Closing TLS here is what the next handshake
    // then fails on, once the largest free block is only about 40 KB.
    if (watched_.connected() && ackMissed(lastError_)) return false;
    drop();
    return false;
  }
  bool subscribe(const char *topic, int qos) override {
    if (!connected()) return false;
    lwmqtt_qos_t granted = (lwmqtt_qos_t)qos;
    lastError_ = lwmqtt_subscribe_one(&client_, lwmqtt_string(topic), granted, timeout_);
    if (lastError_ != LWMQTT_SUCCESS) {
      drop();
      return false;
    }
    return true;
  }
  void disconnect() override {
    if (connected()) lastError_ = lwmqtt_disconnect(&client_, timeout_);
    drop();
  }
  void close() override { drop(); }
  size_t bufferSize() const override { return bufferSize_; }
  Failure failure() override {
    switch (lastError_) {
      case LWMQTT_SUCCESS:
        return None;
      case LWMQTT_CONNECTION_DENIED:
      case LWMQTT_FAILED_SUBSCRIPTION:
        return Refused;
      case LWMQTT_NETWORK_FAILED_CONNECT:
      case LWMQTT_NETWORK_FAILED_READ:
      case LWMQTT_NETWORK_FAILED_WRITE:
        return NetworkFailed;
      case LWMQTT_NETWORK_TIMEOUT:
      case LWMQTT_PONG_TIMEOUT:
        return Timeout;
      default:
        return Other;
    }
  }
  int lastError() override { return (int)lastError_; }
  int returnCode() override { return returnCode_; }
  unsigned long lastInboundAt() const override { return watched_.inboundAt; }
  unsigned long lastOutboundAt() const override { return watched_.outboundAt; }
  bool ping() override {
    if (!connected()) return false;
    const uint8_t pingreq[2] = {0xC0, 0x00};
    return watched_.write(pingreq, 2) == 2;
  }

 private:
  // A late or missing PUBACK keeps the TLS session. A dead socket or a refused connection does not.
  bool keepAfter(lwmqtt_err_t err) {
    if (watched_.connected() && ackMissed(err)) return true;
    drop();
    return false;
  }
  void drop() {
    connected_ = false;
    if (begun_) watched_.stop();
  }

  WatchedClient watched_;
  lwmqtt_client_t client_ = lwmqtt_client_t();
  lwmqtt_arduino_network_t network_ = {nullptr};
  lwmqtt_arduino_timer_t keepAliveTimer_ = {0, 0, nullptr};
  lwmqtt_arduino_timer_t commandTimer_ = {0, 0, nullptr};
  size_t bufferSize_;
  uint8_t *readBuf_;
  uint8_t *writeBuf_;
  String host_;
  String willTopic_;
  String willPayload_;
  uint16_t port_ = 0;
  uint16_t keepAlive_ = 45;
  uint32_t timeout_ = 8000;
  lwmqtt_qos_t willQos_ = LWMQTT_QOS0;
  bool willRetained_ = false;
  bool hasWill_ = false;
  bool begun_ = false;
  bool connected_ = false;
  lwmqtt_err_t lastError_ = LWMQTT_SUCCESS;
  int returnCode_ = 0;
};

}  // namespace

MqttSession *newSession(size_t bufferSize) { return new LwmqttSession(bufferSize); }

}  // namespace iotaps
#endif
