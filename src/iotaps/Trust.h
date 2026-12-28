// What a board trusts IoTAPS's broker with (IoTAPS Library 1.0.2): the tls_trust
// and tls_trust_expires attributes, told from the PEM the board uses without parsing X.509. The
// start of each known certificate's base64 (its DER header and serial number) names it.
//
// The public broker sends its certificate <- YR1, YR2 or YR3 (RSA 2048, until 2028-09-02) <- Root
// YR (RSA 4096, cross-signed by ISRG Root X1, until 2032-09-02). A board that trusts the YR
// intermediates stops at them; one that trusts ISRG Root X1 checks both 4096-bit signatures.
#pragma once
#include <string.h>
#if defined(ESP8266)
#include <pgmspace.h>
// The prefixes stay in flash there: constant text in RAM is what that chip runs short of.
#define IOTAPS_PEM_HAS(pem, text) (strstr_P((pem), PSTR(text)) != nullptr)
#else
#define IOTAPS_PEM_HAS(pem, text) (strstr((pem), (text)) != nullptr)
#endif

// IoTAPSConfig::tlsTrust.
#define IOTAPS_TRUST_AUTO 0
#define IOTAPS_TRUST_ROOTS 1
// The library's own, not for IoTAPSConfig: a trust bundle from IoTAPS, used as given (1.0.2).
#define IOTAPS_TRUST_BUNDLE 2

namespace iotaps {

// tls_trust values (contracts/system_metrics.py). Compare them with strcmp.
const char *const TRUST_LE_YR = "le-yr";     // the Let's Encrypt YR1-YR3 intermediates
const char *const TRUST_ISRG = "isrg-x1x2";  // ISRG Root X1 and X2 (with or without YR)
const char *const TRUST_CUSTOM = "custom";   // the roots given, not Let's Encrypt's
const char *const TRUST_BUNDLE = "bundle";   // a trust bundle IoTAPS sent (its own last day)

inline bool hasIsrgRoot(const char *pem) {
  return pem != nullptr && (IOTAPS_PEM_HAS(pem, "MIIFazCCA1OgAwIBAgIRAIIQz7DSQONZ") ||  // ISRG Root X1
                            IOTAPS_PEM_HAS(pem, "MIICGzCCAaGgAwIBAgIQQdKd0XLq7qeAwSxs6S"));  // ISRG Root X2
}

inline bool hasYrIntermediate(const char *pem) {
  return pem != nullptr && (IOTAPS_PEM_HAS(pem, "MIIE2zCCAsOgAwIBAgIRAKICU") ||  // YR1
                            IOTAPS_PEM_HAS(pem, "MIIE2jCCAsKgAwIBAgIQTr0kl") ||  // YR2
                            IOTAPS_PEM_HAS(pem, "MIIE2jCCAsKgAwIBAgIQdv2+n"));   // YR3
}

// The trust of a PEM used as given: the ISRG roots win (a chain to X1 needs no intermediate).
inline const char *trustKindOf(const char *pem) {
  if (hasIsrgRoot(pem)) return TRUST_ISRG;
  if (hasYrIntermediate(pem)) return TRUST_LE_YR;
  return TRUST_CUSTOM;
}

// The last day (UTC) the trust can verify the broker: the YR intermediates end on 2028-09-02,
// ISRG Root X1 on 2035-06-04 (X2 on 2040-09-17, but the broker's chain is RSA). nullptr: not known
// (a private CA).
inline const char *trustExpires(const char *kind) {
  if (kind == nullptr) return nullptr;
  if (strcmp(kind, TRUST_LE_YR) == 0) return "2028-09-02";
  if (strcmp(kind, TRUST_ISRG) == 0) return "2035-06-04";
  return nullptr;
}

// Of two trusts, the one that stops verifying the broker first; one with no known last day
// (custom) comes after any dated one. nullptr: none.
inline const char *trustEndingFirst(const char *a, const char *b) {
  if (a == nullptr) return b;
  if (b == nullptr) return a;
  const char *endA = trustExpires(a);
  const char *endB = trustExpires(b);
  if (endB == nullptr) return a;
  if (endA == nullptr) return b;
  return strcmp(endB, endA) < 0 ? b : a;  // YYYY-MM-DD sorts as text
}

}  // namespace iotaps
