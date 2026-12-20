// Trust anchors for BearSSL (the "SSLClient" library) made from the connection's PEM at run
// time, so a board on Ethernet or a SIM800 verifies the broker against the same root
// certificate(s) as every other IoTAPS board. Header-only: compiled only by sketches that
// include IoTAPSEthernet.h or IoTAPSCellular.h (with SSLClient installed).
#pragma once

#include <SSLClient.h>
#include <string.h>
#include <time.h>

#include "../Ports.h"
#include "../Protocol.h"

namespace iotaps {

class PemTrust {
 public:
  static const size_t MAX_ANCHORS = 4;

  ~PemTrust() { clear(); }

  // The anchors of every CERTIFICATE block in `pem`; false when none could be read.
  bool load(const char *pem) {
    clear();
    if (pem == nullptr) return false;
    br_pem_decoder_context pemCtx;
    br_pem_decoder_init(&pemCtx);
    der_ = nullptr;
    derLength_ = 0;
    bool inCert = false;
    size_t length = strlen(pem);
    const char *at = pem;
    bool ended = false;  // a final newline ends the last object for the decoder
    while (true) {
      if (length > 0) {
        size_t pushed = br_pem_decoder_push(&pemCtx, at, length);
        at += pushed;
        length -= pushed;
      } else if (!ended) {
        br_pem_decoder_push(&pemCtx, "\n", 1);
        ended = true;
      }
      int event = br_pem_decoder_event(&pemCtx);
      switch (event) {
        case BR_PEM_BEGIN_OBJ:
          inCert = strcmp(br_pem_decoder_name(&pemCtx), "CERTIFICATE") == 0;
          derLength_ = 0;
          br_pem_decoder_setdest(&pemCtx, inCert ? appendDer : nullptr, this);
          break;
        case BR_PEM_END_OBJ:
          if (inCert && count_ < MAX_ANCHORS) addAnchor();
          inCert = false;
          break;
        case BR_PEM_ERROR:
          free(der_);
          der_ = nullptr;
          return count_ > 0;
        default:
          break;
      }
      if (length == 0 && ended && event == 0) break;
    }
    free(der_);
    der_ = nullptr;
    return count_ > 0;
  }

  const br_x509_trust_anchor *anchors() const { return anchors_; }
  size_t count() const { return count_; }

  // BearSSL counts days from 0000-01-01; the core's clock counts seconds from 1970.
  static void verificationTime(time_t now, uint32_t &days, uint32_t &seconds) {
    days = (uint32_t)(now / 86400) + 719528UL;
    seconds = (uint32_t)(now % 86400);
  }

 private:
  static void appendDer(void *self, const void *data, size_t length) {
    PemTrust *t = static_cast<PemTrust *>(self);
    uint8_t *grown = (uint8_t *)realloc(t->der_, t->derLength_ + length);
    if (grown == nullptr) return;
    memcpy(grown + t->derLength_, data, length);
    t->der_ = grown;
    t->derLength_ += length;
  }
  static void appendDn(void *self, const void *data, size_t length) {
    PemTrust *t = static_cast<PemTrust *>(self);
    uint8_t *grown = (uint8_t *)realloc(t->dn_, t->dnLength_ + length);
    if (grown == nullptr) return;
    memcpy(grown + t->dnLength_, data, length);
    t->dn_ = grown;
    t->dnLength_ += length;
  }
  static uint8_t *copy(const void *data, size_t length) {
    uint8_t *out = (uint8_t *)malloc(length > 0 ? length : 1);
    if (out != nullptr) memcpy(out, data, length);
    return out;
  }

  void addAnchor() {
    dn_ = nullptr;
    dnLength_ = 0;
    br_x509_decoder_context *x = (br_x509_decoder_context *)malloc(sizeof(br_x509_decoder_context));
    if (x == nullptr) return;
    br_x509_decoder_init(x, appendDn, this);
    br_x509_decoder_push(x, der_, derLength_);
    br_x509_pkey *key = br_x509_decoder_get_pkey(x);
    if (key == nullptr) {
      free(x);
      free(dn_);
      return;
    }
    br_x509_trust_anchor &ta = anchors_[count_];
    memset(&ta, 0, sizeof(ta));
    ta.dn.data = dn_;
    ta.dn.len = dnLength_;
    ta.flags = br_x509_decoder_isCA(x) ? BR_X509_TA_CA : 0;
    ta.pkey.key_type = key->key_type;
    if (key->key_type == BR_KEYTYPE_RSA) {
      ta.pkey.key.rsa.n = copy(key->key.rsa.n, key->key.rsa.nlen);
      ta.pkey.key.rsa.nlen = key->key.rsa.nlen;
      ta.pkey.key.rsa.e = copy(key->key.rsa.e, key->key.rsa.elen);
      ta.pkey.key.rsa.elen = key->key.rsa.elen;
    } else {
      ta.pkey.key.ec.curve = key->key.ec.curve;
      ta.pkey.key.ec.q = copy(key->key.ec.q, key->key.ec.qlen);
      ta.pkey.key.ec.qlen = key->key.ec.qlen;
    }
    free(x);
    count_++;
  }

  void clear() {
    for (size_t i = 0; i < count_; i++) {
      br_x509_trust_anchor &ta = anchors_[i];
      free(ta.dn.data);
      if (ta.pkey.key_type == BR_KEYTYPE_RSA) {
        free(ta.pkey.key.rsa.n);
        free(ta.pkey.key.rsa.e);
      } else {
        free(ta.pkey.key.ec.q);
      }
    }
    count_ = 0;
  }

  br_x509_trust_anchor anchors_[MAX_ANCHORS];
  size_t count_ = 0;
  uint8_t *der_ = nullptr;
  size_t derLength_ = 0;
  uint8_t *dn_ = nullptr;
  size_t dnLength_ = 0;
};

// SSLClient over any plain client, verifying with PemTrust, with the certificate check time
// taken from the IoTAPS clock before every connection (SSLClient would otherwise use the
// sketch's compile date).
class BearTls {
 public:
  explicit BearTls(int randomPin) : randomPin_(randomPin) {}
  ~BearTls() { delete tls_; }
  bool trust(Client &plain, const char *pem) {
    if (!trust_.load(pem)) return false;
    delete tls_;
    tls_ = new TimedSslClient(plain, trust_.anchors(), trust_.count(), randomPin_);
    if (timeoutMs_ > 0) tls_->setTimeout((unsigned int)timeoutMs_);
    return true;
  }
  // The longest wait for the handshake and for each read (SSLClient's own default is 30 s).
  void setTimeout(unsigned long ms) {
    timeoutMs_ = ms;
    if (tls_ != nullptr && ms > 0) tls_->setTimeout((unsigned int)ms);
  }
  bool ready() const { return tls_ != nullptr; }
  Client &client() { return *tls_; }
  int error(char *text, size_t size) {
    if (tls_ == nullptr) return 0;
    int code = tls_->getWriteError();
    if (code != 0 && size > 0) snprintf(text, size, "SSLClient error %d", code);
    return code;
  }

 private:
  class TimedSslClient : public SSLClient {
   public:
    TimedSslClient(Client &plain, const br_x509_trust_anchor *anchors, size_t count, int pin)
        : SSLClient(plain, anchors, count, pin, 1, SSLClient::SSL_WARN) {}
    int connect(IPAddress ip, uint16_t port) override {
      setTime();
      return SSLClient::connect(ip, port);
    }
    int connect(const char *host, uint16_t port) override {
      setTime();
      return SSLClient::connect(host, port);
    }

   private:
    void setTime() {
      uint32_t days, seconds;
      PemTrust::verificationTime(iotaps::now(), days, seconds);
      setVerificationTime(days, seconds);
    }
  };

  int randomPin_;
  unsigned long timeoutMs_ = 0;
  PemTrust trust_;
  TimedSslClient *tls_ = nullptr;
};

}  // namespace iotaps
