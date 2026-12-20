// IoTAPS over a GSM/LTE modem with "TinyGSM": SIM7600, SIM7000 (SIM7000SSL), A7670/A7672,
// BG96 and other LTE modems verify the broker in the modem (the root certificate is loaded
// onto it); a SIM800/SIM808 runs TLS on the board with "SSLClient" instead, as its own TLS is
// too old for IoTAPS.
//
//   #define TINY_GSM_MODEM_SIM7600            // your modem, before TinyGsmClient.h
//   #include <TinyGsmClient.h>
//   #include <IoTAPS.h>
//   #include <IoTAPSCellular.h>
//
//   HardwareSerial &modemSerial = Serial1;
//   TinyGsm modem(modemSerial);
//   IoTAPSCellular cellular(modem, "internet");  // the APN; IoTAPSCellular(modem, apn, user, password, pin)
//
//   void setup() {
//     modemSerial.begin(115200, SERIAL_8N1, 26, 27);
//     IoTAPSConfig config; ...
//     IoTAPS.begin(cellular, config);
//   }
//
// The modem is brought up one step per IoTAPS.run(): AT, SIM, registration, data. Each step
// waits only as long as the modem takes to answer one AT command (registration can take a
// minute; run() stays responsive meanwhile). The clock comes from the network (AT+CCLK).
// Every envelope carries cell_csq (0-31) and cell_signal_pct.
//
// Define IOTAPS_CELLULAR_SSLCLIENT before this header to run TLS on the board for any modem.
#pragma once

#if !defined(SRC_TINYGSMCLIENT_H_)
#error "Define your modem (TINY_GSM_MODEM_...) and #include <TinyGsmClient.h> before IoTAPSCellular.h"
#endif

#include "IoTAPS.h"
#include "iotaps/Protocol.h"

#if defined(TINY_GSM_MODEM_SIM800) || defined(TINY_GSM_MODEM_SIM808) || defined(TINY_GSM_MODEM_SIM868) || \
    defined(TINY_GSM_MODEM_SIM900) || defined(TINY_GSM_MODEM_A6) || defined(TINY_GSM_MODEM_A7) ||         \
    defined(TINY_GSM_MODEM_M590) || defined(TINY_GSM_MODEM_SIM7000)
#ifndef IOTAPS_CELLULAR_SSLCLIENT
#define IOTAPS_CELLULAR_SSLCLIENT
#endif
#endif
// A modem whose TLS cannot be given the root certificate never verifies the broker: TLS runs
// on the board then.
#if !defined(TINY_GSM_MODEM_CAN_SPECIFY_CERTS) || !defined(TINY_GSM_MODEM_CAN_LOAD_CERTS)
#ifndef IOTAPS_CELLULAR_SSLCLIENT
#define IOTAPS_CELLULAR_SSLCLIENT
#endif
#endif

#if defined(IOTAPS_CELLULAR_SSLCLIENT)
#include "iotaps/platform/PemTrust.h"
#endif

namespace iotaps {
// A TinyGSM client whose connect(host, port) waits at most `timeoutS` (TinyGSM's own default
// is up to 75 s, during which a board without a network task would stop).
template <class Base>
class TimedGsmClient : public Base {
 public:
  using Base::Base;
  int timeoutS = 10;
  int connect(const char *host, uint16_t port) override { return Base::connect(host, port, timeoutS); }
  using Base::connect;
};
}  // namespace iotaps

class IoTAPSCellular : public iotaps::Network {
 public:
  static const unsigned long STEP_RETRY_MS = 5000;
  static const unsigned long RESTART_AFTER_MS = 180000;  // no data connection for 3 minutes: restart the modem

  IoTAPSCellular(TinyGsm &modem, const char *apn, const char *user = "", const char *password = "",
                 const char *pin = "", int randomPin = -1)
      : modem_(modem),
        apn_(apn),
        user_(user),
        password_(password),
        pin_(pin),
        plain_(modem, 1),
#if defined(IOTAPS_CELLULAR_SSLCLIENT)
        underTls_(modem, 0),
        tls_(randomPin)
#else
        context_(modem, (uint8_t)0),
        tls_(modem, (uint8_t)0, (uint8_t)0)
#endif
  {
    (void)randomPin;
  }

  const char *kind() const override { return "cellular"; }
  void begin() override { since_ = millis(); }
  bool step(unsigned long now) override {
    if (stage_ == Online) {
      if (now - checkedAt_ < STEP_RETRY_MS) return true;
      checkedAt_ = now;
      if (modem_.isGprsConnected()) return true;
      Serial.println("\nThe modem lost its data connection");
      stage_ = Registering;
      since_ = now;
      return false;
    }
    if (checkedAt_ != 0 && now - checkedAt_ < (stage_ == Registering ? 1000UL : STEP_RETRY_MS)) return false;
    checkedAt_ = now;
    if (now - since_ >= RESTART_AFTER_MS) {
      Serial.println("\nNo data connection for 3 minutes: restarting the modem");
      modem_.restart(pin_[0] != '\0' ? pin_ : nullptr);
      stage_ = Starting;
      since_ = now;
      return false;
    }
    switch (stage_) {
      case Starting:
        if (!modem_.testAT(1000)) return false;
        modem_.init(pin_[0] != '\0' ? pin_ : nullptr);
        stage_ = Sim;
        return false;
      case Sim: {
        SimStatus sim = modem_.getSimStatus(2000);
        if (sim == SIM_LOCKED && pin_[0] != '\0') modem_.simUnlock(pin_);
        if (sim == SIM_READY) stage_ = Registering;
        if (sim == SIM_ERROR) Serial.print(" (no SIM card?)");
        return false;
      }
      case Registering:
        if (!modem_.isNetworkConnected()) return false;
        stage_ = Data;
        return false;
      case Data:
        if (!modem_.isGprsConnected() && !modem_.gprsConnect(apn_, user_, password_)) return false;
        stage_ = Online;
        since_ = now;
#if !defined(IOTAPS_CELLULAR_SSLCLIENT)
        loadTrust();
#endif
        return true;
      case Online:
        return true;
    }
    return false;
  }
  void reset() override {
    secure().stop();
    modem_.gprsDisconnect();
    stage_ = Registering;
    since_ = millis();
  }
  String describe() override {
    return "operator " + modem_.getOperator() + ", IP " + modem_.getLocalIP() + ", signal " +
           String((int)modem_.getSignalQuality()) + "/31";
  }
  bool trust(const char *pem) override {
#if defined(IOTAPS_CELLULAR_SSLCLIENT)
    return tls_.trust(underTls_, pem);
#else
    if (pem == nullptr || strstr(pem, "-----BEGIN CERTIFICATE-----") == nullptr) return false;
    pem_ = pem;
    return true;  // loaded onto the modem once it answers (loadTrust)
#endif
  }
  Client &secure() override {
#if defined(IOTAPS_CELLULAR_SSLCLIENT)
    return tls_.client();
#else
    return tls_;
#endif
  }
  void setTimeouts(unsigned long tcpMs, uint16_t tlsSeconds) override {
    int tcpS = tcpMs > 0 ? (int)((tcpMs + 999) / 1000) : 10;
    plain_.timeoutS = tcpS;
#if defined(IOTAPS_CELLULAR_SSLCLIENT)
    underTls_.timeoutS = tcpS;
    tls_.setTimeout((unsigned long)tcpS * 1000UL + (unsigned long)tlsSeconds * 1000UL);
#else
    tls_.timeoutS = tcpS + tlsSeconds;  // the modem connects and shakes hands in one command
#endif
  }
  int tlsError(char *text, size_t size) override {
#if defined(IOTAPS_CELLULAR_SSLCLIENT)
    return tls_.error(text, size);
#else
    (void)text, (void)size;
    return 0;
#endif
  }
  Client *plain() override { return &plain_; }
  time_t syncedTime() override {
#if defined(TINY_GSM_MODEM_HAS_TIME)
    if (stage_ != Online || millis() - clockAskedAt_ < 2000) return 0;
    clockAskedAt_ = millis();
    int year, month, day, hour, minute, second;
    float zone;
    // Local time and its offset (AT+CCLK); the offset brings it back to UTC.
    if (!modem_.getNetworkTime(&year, &month, &day, &hour, &minute, &second, &zone) || year < 2023) return 0;
    long local = iotaps::protocol::daysFromCivil(year, (unsigned)month, (unsigned)day) * 86400L + hour * 3600L +
                 minute * 60L + second;
    return (time_t)(local - (long)(zone * 3600.0f));
#else
    return 0;
#endif
  }
  void addMetrics(JsonObject values) override {
    if (stage_ != Online) return;
    if (millis() - signalAt_ >= 15000 || signalAt_ == 0) {
      csq_ = modem_.getSignalQuality();
      signalAt_ = millis() | 1;
    }
    if (csq_ < 0 || csq_ > 31) return;  // 99: unknown
    values["cell_csq"] = csq_;
    values["cell_signal_pct"] = (int)(csq_ * 100 / 31);
  }

 private:
  enum Stage : uint8_t { Starting, Sim, Registering, Data, Online };

#if !defined(IOTAPS_CELLULAR_SSLCLIENT)
  // The root certificate goes onto the modem once, before the first TLS connection.
  void loadTrust() {
    if (trustLoaded_ || pem_ == nullptr || stage_ != Online) return;
    if (!modem_.loadCertificate("iotaps-ca.pem", pem_, (uint16_t)strlen(pem_))) {
      Serial.println("The modem did not take the root certificate: the connection will fail");
      return;
    }
    modem_.convertCACertificate("iotaps-ca.pem");
    context_.setCACertName("iotaps-ca.pem");
    context_.setSSLAuthMode(SSLAuthMode::CA_VALIDATION);  // never without verification
    trustLoaded_ = true;
  }
#endif

  TinyGsm &modem_;
  const char *apn_, *user_, *password_, *pin_;
  Stage stage_ = Starting;
  unsigned long since_ = 0, checkedAt_ = 0, clockAskedAt_ = 0, signalAt_ = 0;
  int csq_ = 99;
  iotaps::TimedGsmClient<TinyGsmClient> plain_;
#if defined(IOTAPS_CELLULAR_SSLCLIENT)
  iotaps::TimedGsmClient<TinyGsmClient> underTls_;
  iotaps::BearTls tls_;
#else
  TinyGsmSecureContext context_;
  iotaps::TimedGsmClient<TinyGsmClientSecure> tls_;
  const char *pem_ = nullptr;
  bool trustLoaded_ = false;
#endif
};
