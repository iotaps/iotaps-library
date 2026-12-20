// IoTAPS over any network the library has no adapter for: hand it a TLS Client that already
// works, a function that says whether the network is up, and a function that makes the
// client verify the broker against the root certificate(s). The library never connects with
// a client that was not given the certificate: trust() must return true.
//
//   WiFiClientSecure tls;                              // any TLS Client
//   IoTAPSClient network(tls,
//       [] { return WiFi.status() == WL_CONNECTED; },
//       [](const char *pem) { tls.setCACert(pem); return true; });
//   ...
//   IoTAPS.begin(network, config);
#pragma once

#include "IoTAPS.h"

class IoTAPSClient : public iotaps::Network {
 public:
  typedef std::function<bool()> UpFunction;
  typedef std::function<bool(const char *pem)> TrustFunction;

  IoTAPSClient(Client &tls, UpFunction isUp, TrustFunction trust, const char *kind = "custom")
      : tls_(tls), isUp_(isUp), trust_(trust), kind_(kind) {}
  // Optional: a plain TCP client for the HTTP Date clock, and a clock source.
  void setPlainClient(Client &plain) { plain_ = &plain; }
  void setClock(std::function<time_t()> clock) { clock_ = clock; }

  const char *kind() const override { return kind_; }
  void begin() override {}
  bool step(unsigned long) override { return isUp_ ? isUp_() : true; }
  void reset() override { tls_.stop(); }
  bool trust(const char *pem) override { return trust_ && trust_(pem); }
  Client &secure() override { return tls_; }
  Client *plain() override { return plain_; }
  time_t syncedTime() override { return clock_ ? clock_() : 0; }

 private:
  Client &tls_;
  UpFunction isUp_;
  TrustFunction trust_;
  const char *kind_;
  Client *plain_ = nullptr;
  std::function<time_t()> clock_;
};
