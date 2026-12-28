// An update over the air: HTTPS GET of the image, streamed into the board's updater while
// hashed. The last bytes are held back until the SHA-256 matched the order, so an image that
// does not match never completes and every failure ends with the updater aborted. A board built
// with the platform's signing keys (Defaults.h) also needs the platform's signature, checked
// before anything is downloaded (1.0.2).
#pragma once

#include "Ports.h"
#include "Protocol.h"
#include "Sha256.h"
#include "Defaults.h"  // IOTAPS_SIGNING_KEYS

namespace iotaps {
// Whether this build carries the platform's signing keys (fw_features "signed").
bool signingKeysBuiltIn();
// The same, as the compiler sees it (Defaults.h): what needs the keys is left out of a build
// without them, as a Library Manager build is (1.0.2, the trust update).
struct CompiledSigningKey {
  const char *id;
  const char *hex;
};
constexpr CompiledSigningKey COMPILED_SIGNING_KEYS[] = {IOTAPS_SIGNING_KEYS{nullptr, nullptr}};
constexpr bool SIGNING_KEYS_COMPILED_IN = COMPILED_SIGNING_KEYS[0].id != nullptr;
// Why a board with the platform's keys refuses an order before downloading it; "" when it may go
// (and always without keys). 1.0.2: the v2 signature binds the image, its device type, its version
// and the downgrade mark, and an image older than the running `firmware` needs that mark.
String otaRefusal(const protocol::OtaOrder &order, const char *firmware);
// Why a board refuses a trust bundle's manifest (1.0.2): "" when one of its signatures is the
// platform's. A board without the platform's keys takes no bundle at all.
String trustRefusal(const protocol::TrustManifest &manifest);
#if defined(IOTAPS_HOST_TEST)
void trustSigningKeyForTests(const char *id, const char *hex);  // nullptr: back to the built-in ones
#endif

class OtaDownload {
 public:
  static const unsigned long DATA_TIMEOUT_MS = 20000;  // no byte for this long: the download stopped
  static const unsigned long HEADER_TIMEOUT_MS = 15000;  // the status line and every header, together
  static const int MAX_HEADER_LINES = 64;
  // A download that trickles never ends otherwise: it gets 5 minutes plus a second per KB.
  static const unsigned long TOTAL_BASE_MS = 300000;
  static const unsigned long MS_PER_KB = 1000;
  static const size_t HOLD_BACK = 256;

  OtaDownload(Network &network, Updater &updater, Platform &platform)
      : net_(network), updater_(updater), plat_(platform) {}
  // "" when the image is written and verified (the board may restart into it); else why not.
  String run(const protocol::OtaOrder &order);
  // Over any client (the core passes the network's): the parts, for host tests.
  String fetch(Client &client, const String &host, uint16_t port, const String &path, const protocol::OtaOrder &order);

 private:
  bool readLine(Client &client, String &line, unsigned long timeoutMs);
  int readSome(Client &client, uint8_t *buffer, size_t wanted, unsigned long &lastData);
  String body(Client &client, bool chunked, long contentLength, const protocol::OtaOrder &order);
  bool consume(const uint8_t *data, size_t length, size_t &done, const protocol::OtaOrder &order, String &why);

  Network &net_;
  Updater &updater_;
  Platform &plat_;
  Sha256 sha_;
  uint8_t hold_[HOLD_BACK];
  size_t held_ = 0;
  bool started_ = false;
};

}  // namespace iotaps
