// Several networks, one at a time: Wi-Fi, then Ethernet, then cellular,
// in the order the sketch adds them.
//
//   IoTAPSEsp32Ethernet ethernet;
//   IoTAPS.addNetwork(IoTAPS.wifi()).addNetwork(ethernet);
//   IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, DEVICE_ID, SECRET);
//
// The board moves to the next network when the one in use has had no IP connection, or has not
// reached IoTAPS, for `config.failoverMs` (60 s). While it is on a later network it tries the
// earlier ones again, one every `config.failbackMs` (5 min), each for up to `failoverMs`, and goes
// back as soon as one has an IP connection. Each network keeps its own TLS client, trust and
// clock; the broker's session talks to whichever is in use through one forwarding client. Every
// step returns at once, as for a single network (on a board without a network task the steps run
// inside IoTAPS.run(): a probe of an earlier network takes every other step, so no step waits
// longer than one network's own limits).
#pragma once
#include "Ports.h"
#include "Trust.h"

namespace iotaps {

class MultiNetwork : public Network {
 public:
  static const int MAX_NETWORKS = 4;

  // Adds a network; false when the list is full or the network is already in it.
  bool add(Network &network) {
    if (count_ >= MAX_NETWORKS) return false;
    for (int i = 0; i < count_; i++) {
      if (nets_[i] == &network) return false;
    }
    nets_[count_] = &network;
    trusted_[count_] = true;
    count_++;
    return true;
  }
  int size() const { return count_; }
  int active() const { return active_; }
  Network *at(int index) const { return index >= 0 && index < count_ ? nets_[index] : nullptr; }
  void setTimes(unsigned long failoverMs, unsigned long failbackMs) {
    failoverMs_ = failoverMs;
    failbackMs_ = failbackMs;
  }

  // -- Network
  const char *kind() const override { return count_ > 0 ? nets_[active_]->kind() : "none"; }
  bool needsSsid() const override {
    for (int i = 0; i < count_; i++) {
      if (nets_[i]->needsSsid()) return true;
    }
    return false;
  }
  void configure(const char *ssid, const char *password) override {
    for (int i = 0; i < count_; i++) {
      if (nets_[i]->needsSsid()) nets_[i]->configure(ssid, password);
    }
  }
  void begin() override {
    for (int i = 0; i < count_; i++) nets_[i]->begin();
  }
  bool step(unsigned long now) override {
    if (count_ == 0) return false;
    if (!started_) {
      started_ = true;
      troubleSince_ = activeSince_ = now;
      active_ = firstTrusted(0);
    }
    int probe = failback(now);
    if (probe > 0) return false;  // switched back: the core starts over on it
    if (probe == 0) return up_;   // this step was the probe's
    bool up = nets_[active_]->step(now);
    up_ = up;
    if (up && linked_) {
      troubleSince_ = now;
    } else if (count_ > 1 && now - troubleSince_ >= failoverMs_) {
      int next = nextTrusted(active_);
      if (next != active_) {
        switchTo(next, now, up ? "IoTAPS unreachable" : "no connection");
        return false;
      }
      troubleSince_ = now;
    }
    return up;
  }
  // While the board is connected: the earlier networks are still tried again now and then.
  void poll(unsigned long now) override {
    if (started_ && count_ > 1) failback(now);
  }
  void reset() override {
    if (count_ == 0) return;
    nets_[active_]->reset();
  }
  String describe() override {
    if (count_ == 0) return String();
    String about = nets_[active_]->describe();
    if (count_ == 1) return about;
    String text = String(nets_[active_]->kind());
    if (about.length() > 0) text += String(", ") + about;
    return text;
  }
  void trustMode(uint8_t mode) override {
    for (int i = 0; i < count_; i++) nets_[i]->trustMode(mode);
  }
  // tls_trust (1.0.2): the trust that ends first among the networks that took the roots, since
  // through that one the board stops reaching IoTAPS first.
  const char *trustKind() override { return trustKind_; }
  // A trust bundle goes to every network, so each must take one.
  bool trustUpdates() override {
    for (int i = 0; i < count_; i++) {
      if (!nets_[i]->trustUpdates()) return false;
    }
    return count_ > 0;
  }
  // Each network loads the trust itself; one that cannot verify with it is left out.
  bool trust(const char *rootCaPem) override {
    bool any = false;
    trustKind_ = nullptr;
    for (int i = 0; i < count_; i++) {
      trusted_[i] = nets_[i]->trust(rootCaPem);
      any = any || trusted_[i];
      if (!trusted_[i]) continue;
      const char *own = nets_[i]->trustKind();
      trustKind_ = trustEndingFirst(trustKind_, own != nullptr ? own : trustKindOf(rootCaPem));
    }
    if (any && !trusted_[active_]) active_ = firstTrusted(0);
    return any;
  }
  Client &secure() override {
    forward_.owner = this;
    return forward_;
  }
  Client &secureFor(const char *host, uint16_t port) override { return nets_[active_]->secureFor(host, port); }
  bool limitTxPower(float dBm) override {
    bool any = false;
    for (int i = 0; i < count_; i++) any = nets_[i]->limitTxPower(dBm) || any;
    return any;
  }
  void setTimeouts(unsigned long tcpMs, uint16_t tlsSeconds) override {
    for (int i = 0; i < count_; i++) nets_[i]->setTimeouts(tcpMs, tlsSeconds);
  }
  int tlsError(char *text, size_t size) override { return count_ ? nets_[active_]->tlsError(text, size) : 0; }
  bool linkUp() override { return count_ == 0 || nets_[active_]->linkUp(); }
  String downReason() override { return count_ ? nets_[active_]->downReason() : String(); }
  Client *plain() override { return count_ ? nets_[active_]->plain() : nullptr; }
  void startClock() override {
    if (count_) nets_[active_]->startClock();
  }
  time_t syncedTime() override { return count_ ? nets_[active_]->syncedTime() : 0; }
  void addMetrics(JsonObject values) override {
    if (count_) nets_[active_]->addMetrics(values);
  }
  String ip() override { return count_ ? nets_[active_]->ip() : String(); }
  String mac() override { return count_ ? nets_[active_]->mac() : String(); }
  void addDetails(JsonObject attributes, bool identifying) override {
    if (count_) nets_[active_]->addDetails(attributes, identifying);
  }
  void linkState(bool linked, unsigned long now) override {
    if (linked && !linked_) troubleSince_ = now;
    linked_ = linked;
  }
  unsigned long switches() const override { return switches_; }
  const char *switchReason() const override { return reason_; }

 private:
  // The broker's client: whatever the network in use gives.
  class Forward : public Client {
   public:
    MultiNetwork *owner = nullptr;
    Client &to() { return owner->nets_[owner->active_]->secure(); }
    int connect(IPAddress ip, uint16_t port) override { return to().connect(ip, port); }
    int connect(const char *host, uint16_t port) override { return to().connect(host, port); }
    size_t write(uint8_t c) override { return to().write(c); }
    size_t write(const uint8_t *buf, size_t size) override { return to().write(buf, size); }
    int available() override { return to().available(); }
    int read() override { return to().read(); }
    int read(uint8_t *buf, size_t size) override { return to().read(buf, size); }
    int peek() override { return to().peek(); }
    void flush() override { to().flush(); }
    void stop() override { to().stop(); }
    uint8_t connected() override { return to().connected(); }
    operator bool() override { return (bool)to(); }
  };

  int firstTrusted(int from) const {
    for (int i = from; i < count_; i++) {
      if (trusted_[i]) return i;
    }
    for (int i = 0; i < from && i < count_; i++) {
      if (trusted_[i]) return i;
    }
    return 0;
  }
  int nextTrusted(int from) const {
    for (int step = 1; step <= count_; step++) {
      int i = (from + step) % count_;
      if (trusted_[i]) return i;
    }
    return from;
  }
  void switchTo(int next, unsigned long now, const char *why) {
    nets_[active_]->secure().stop();
    nets_[active_]->reset();
    if (probing_ >= 0 && probing_ != next) nets_[probing_]->reset();
    probing_ = -1;
    active_ = next;
    reason_ = why;
    switches_++;
    troubleSince_ = activeSince_ = now;
    linked_ = false;
    up_ = false;
  }
  // On a later network, every failbackMs: the next earlier network is tried again (see stepProbe).
  int failback(unsigned long now) {
    if (probing_ < 0) {
      if (active_ == firstTrusted(0) || now - activeSince_ < failbackMs_) return -1;
      int from = probeFrom_ < active_ ? probeFrom_ : 0;
      probing_ = -1;
      for (int i = from; i < active_; i++) {
        if (trusted_[i]) {
          probing_ = i;
          break;
        }
      }
      if (probing_ < 0) {
        probeFrom_ = 0;
        activeSince_ = now;
        return -1;
      }
      probeStart_ = now;
      probeTurn_ = false;
    }
    return stepProbe(now);
  }
  // Every other step goes to the earlier network being tried again: 1 when it is back (the board
  // switches to it), 0 when this step was the probe's, -1 when the step is the network's in use.
  int stepProbe(unsigned long now) {
    if (now - probeStart_ >= failoverMs_) {
      nets_[probing_]->reset();
      probeFrom_ = probing_ + 1;  // the next earlier network gets the next try
      probing_ = -1;
      activeSince_ = now;  // the next try after another failbackMs
      return -1;
    }
    probeTurn_ = !probeTurn_;
    if (!probeTurn_) return -1;
    if (!nets_[probing_]->step(now)) return 0;
    probeFrom_ = 0;
    switchTo(probing_, now, "an earlier network is back");
    return 1;
  }

  Network *nets_[MAX_NETWORKS] = {nullptr, nullptr, nullptr, nullptr};
  bool trusted_[MAX_NETWORKS] = {false, false, false, false};
  const char *trustKind_ = nullptr;  // Trust.h's names; nullptr: no network took the roots
  int count_ = 0;
  int active_ = 0;
  int probing_ = -1;  // the earlier network being tried again; -1: none
  int probeFrom_ = 0;
  bool probeTurn_ = false;
  bool started_ = false;
  bool linked_ = false;
  bool up_ = false;
  unsigned long failoverMs_ = 60000;
  unsigned long failbackMs_ = 300000;
  unsigned long troubleSince_ = 0;
  unsigned long activeSince_ = 0;
  unsigned long probeStart_ = 0;
  unsigned long switches_ = 0;
  const char *reason_ = "";
  Forward forward_;
};

}  // namespace iotaps
