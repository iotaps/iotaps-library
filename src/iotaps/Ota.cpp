// Updates over the air (see Ota.h).
#define IOTAPS_LIBRARY_SOURCE  // IoTAPS.h: this is the library, not a sketch
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include "../IoTAPS.h"
#include "Ota.h"

#include "Defaults.h"
#include "Ed25519.h"

#include <stdlib.h>
#include <string.h>

namespace iotaps {

String OtaDownload::run(const protocol::OtaOrder &order) {
  String host, path;
  uint16_t port = 443;
  if (!protocol::splitHttpsUrl(order.url, host, port, path)) return "the download address is not usable";
  Client &client = net_.secureFor(host.c_str(), port);
  String why = fetch(client, host, port, path, order);
  client.stop();
  return why;
}

bool OtaDownload::readLine(Client &client, String &line, unsigned long timeoutMs) {
  line = "";
  unsigned long started = millis();
  while (millis() - started < timeoutMs) {
    int c = client.read();
    if (c < 0) {
      if (!client.connected() && client.available() <= 0) return false;
      plat_.idle();
      busyTick();
      delay(2);
      continue;
    }
    if (c == '\n') {
      line.trim();
      return true;
    }
    if (line.length() < 512) line += (char)c;
  }
  return false;
}

int OtaDownload::readSome(Client &client, uint8_t *buffer, size_t wanted, unsigned long &lastData) {
  int available = client.available();
  if (available > 0) {
    size_t take = (size_t)available < wanted ? (size_t)available : wanted;
    int got = client.read(buffer, take);
    if (got > 0) {
      lastData = millis();
      return got;
    }
  }
  if (!client.connected() && client.available() <= 0) return -1;
  if (millis() - lastData >= DATA_TIMEOUT_MS) return -2;
  plat_.idle();
  busyTick();
  delay(5);
  return 0;
}

bool OtaDownload::consume(const uint8_t *data, size_t length, size_t &done, const protocol::OtaOrder &order,
                          String &why) {
  if (done + length > order.size) {
    why = "the download is longer than ordered";
    return false;
  }
  size_t holdBack = order.size < HOLD_BACK ? order.size : HOLD_BACK;
  size_t holdFrom = order.size - holdBack;
  sha_.update(data, length);
  size_t direct = done < holdFrom ? (length < holdFrom - done ? length : holdFrom - done) : 0;
  if (direct > 0 && !updater_.write(data, direct, why)) {
    why = "cannot write the update: " + why;
    return false;
  }
  size_t rest = length - direct;
  memcpy(hold_ + held_, data + direct, rest);
  held_ += rest;
  done += length;
  return true;
}

String OtaDownload::body(Client &client, bool chunked, long contentLength, const protocol::OtaOrder &order) {
  (void)contentLength;
  uint8_t buffer[512];
  size_t done = 0;
  unsigned long lastData = millis();
  unsigned long started = lastData;
  unsigned long allowed = TOTAL_BASE_MS + (unsigned long)(order.size / 1024) * MS_PER_KB;
  int shown = -1;
  String why;
  long chunkLeft = chunked ? 0 : -1;
  while (done < order.size) {
    if (millis() - started >= allowed) {
      return "the download is too slow: " + String((unsigned long)done) + " of " + String((unsigned long)order.size) +
             " bytes in " + String((millis() - started) / 1000) + " s";
    }
    if (chunked && chunkLeft == 0) {
      String line;
      if (!readLine(client, line, DATA_TIMEOUT_MS)) break;
      if (line.length() == 0) continue;  // the CRLF after a chunk
      chunkLeft = strtol(line.c_str(), nullptr, 16);
      if (chunkLeft <= 0) break;  // the last chunk
      lastData = millis();
    }
    size_t wanted = order.size - done;
    if (wanted > sizeof(buffer)) wanted = sizeof(buffer);
    if (chunked && (size_t)chunkLeft < wanted) wanted = (size_t)chunkLeft;
    int got = readSome(client, buffer, wanted, lastData);
    if (got < 0) break;
    if (got == 0) continue;
    if (!consume(buffer, (size_t)got, done, order, why)) return why;
    plat_.idle();  // a fast download is a long loop too: the watchdog, and the status LED
    busyTick();
    if (chunked) chunkLeft -= got;
    int percent = (int)((unsigned long long)done * 10 / order.size) * 10;
    if (percent != shown) {
      textOut().print("Update: ");
      textOut().print(percent);
      textOut().println("%");
      shown = percent;
    }
  }
  if (done != order.size) {
    return "the download stopped at " + String((unsigned long)done) + " of " + String((unsigned long)order.size) +
           " bytes";
  }
  char hex[65];
  sha_.finishHex(hex);
  // The order's signature was checked before the download (otaRefusal): the image is the one it names.
  if (!order.sha256.equalsIgnoreCase(hex)) return "the image's SHA-256 does not match the order";
  // Verified: the held-back bytes complete the image.
  if (held_ > 0 && !updater_.write(hold_, held_, why)) return "cannot write the update: " + why;
  if (!updater_.end(why)) return "cannot finish the update: " + why;
  return "";
}

namespace {

struct SigningKey {
  const char *id;
  const char *hex;
};
constexpr SigningKey SIGNING_KEYS[] = {IOTAPS_SIGNING_KEYS{nullptr, nullptr}};
#if defined(IOTAPS_HOST_TEST)
const SigningKey *trusted = SIGNING_KEYS;
#else
// Fixed at build time: a build without keys leaves the Ed25519 code out altogether.
constexpr const SigningKey *trusted = SIGNING_KEYS;
#endif

bool fromHex(const String &text, uint8_t *out, size_t length) {
  if (text.length() != length * 2) return false;
  for (size_t i = 0; i < length; i++) {
    char hi = text[2 * i], lo = text[2 * i + 1];
    if (!isxdigit((unsigned char)hi) || !isxdigit((unsigned char)lo)) return false;
    auto nibble = [](char c) { return (uint8_t)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10); };
    out[i] = (uint8_t)(nibble(hi) << 4 | nibble(lo));
  }
  return true;
}

}  // namespace

bool signingKeysBuiltIn() { return trusted[0].id != nullptr; }

#if defined(IOTAPS_HOST_TEST)
void trustSigningKeyForTests(const char *id, const char *hex) {
  static SigningKey keys[2] = {{nullptr, nullptr}, {nullptr, nullptr}};
  keys[0] = {id, hex};
  trusted = id != nullptr ? keys : SIGNING_KEYS;
}
#endif

namespace {
enum Signed { SIGNED, BAD_SIGNATURE, NO_KNOWN_KEY };
// Whether one of up to two signatures (key ID, hex) over `message` is by a key this board trusts.
Signed signedBy(const String &message, const String keys[2], const String sigs[2]) {
  for (const SigningKey *key = trusted; key->id != nullptr; key++) {
    for (int i = 0; i < 2; i++) {
      if (keys[i] != key->id) continue;
      uint8_t publicKey[32], signature[64];
      if (!fromHex(key->hex, publicKey, 32) || !fromHex(sigs[i], signature, 64) ||
          !ed25519Verify(signature, (const uint8_t *)message.c_str(), message.length(), publicKey)) {
        return BAD_SIGNATURE;
      }
      return SIGNED;
    }
  }
  return NO_KNOWN_KEY;
}
}  // namespace

String otaRefusal(const protocol::OtaOrder &order, const char *firmware) {
  if (!signingKeysBuiltIn()) return String();
  if (order.sigKey[0].length() == 0) return IOTAPS_FLASH_TEXT("the update order has no v2 signature (IoTAPS Library 1.0.2 needs one)");
  switch (signedBy(protocol::otaSigningMessage(order), order.sigKey, order.sigHex)) {
    case SIGNED:
      break;
    case BAD_SIGNATURE:
      return IOTAPS_FLASH_TEXT("the update's signature is not the platform's");
    default:
      return IOTAPS_FLASH_TEXT("the update is not signed with a key this board trusts");
  }
  // An older image goes only where IoTAPS was asked for it: an old order sent again cannot take the
  // board back to an old firmware.
  if (!order.downgrade && protocol::olderFirmware(order.version.c_str(), firmware)) {
    String why = order.version;
    why += IOTAPS_FLASH_TEXT(" is older than the running firmware (");
    why += String(firmware).substring(0, 64);
    why += IOTAPS_FLASH_TEXT(") and the order is not a downgrade");
    return why;
  }
  return String();
}

String trustRefusal(const protocol::TrustManifest &manifest) {
  if (!signingKeysBuiltIn()) return IOTAPS_FLASH_TEXT("this board has no platform keys to check it with");
  switch (signedBy(protocol::trustSigningMessage(manifest), manifest.sigKey, manifest.sigHex)) {
    case SIGNED:
      return String();
    case BAD_SIGNATURE:
      return IOTAPS_FLASH_TEXT("its signature is not the platform's");
    default:
      return IOTAPS_FLASH_TEXT("it is not signed with a key this board trusts");
  }
}

String OtaDownload::fetch(Client &client, const String &host, uint16_t port, const String &path,
                          const protocol::OtaOrder &order) {
  sha_.reset();
  held_ = 0;
  if (!client.connect(host.c_str(), port)) {
    char tls[96] = {0};
    int error = net_.tlsError(tls, sizeof(tls));
    String why = "download failed: cannot connect to " + host + ":" + String(port);
    if (error != 0) why += String(" (TLS: ") + tls + ")";
    return why;
  }
  String request = "GET " + path + " HTTP/1.1\r\nHost: " + host +
                   "\r\nUser-Agent: iotaps-universal/" IOTAPS_VERSION "\r\nAccept-Encoding: identity\r\n"
                   "Connection: close\r\n\r\n";
  if (client.write((const uint8_t *)request.c_str(), request.length()) != request.length()) {
    return "download failed: the request could not be sent";
  }
  String line;
  unsigned long asked = millis();
  if (!readLine(client, line, HEADER_TIMEOUT_MS)) return "download failed: no answer";
  int space = line.indexOf(' ');
  int code = space > 0 ? line.substring(space + 1, space + 4).toInt() : 0;
  if (!line.startsWith("HTTP/1.") || code == 0) return "download failed: not an HTTP answer";
  long contentLength = -1;
  bool chunked = false;
  for (int lines = 0;; lines++) {
    unsigned long spent = millis() - asked;
    if (lines >= MAX_HEADER_LINES || spent >= HEADER_TIMEOUT_MS) return "download failed: the headers do not end";
    if (!readLine(client, line, HEADER_TIMEOUT_MS - spent)) return "download failed: the headers stopped";
    if (line.length() == 0) break;
    int colon = line.indexOf(':');
    if (colon <= 0) continue;
    String name = line.substring(0, colon);
    String value = line.substring(colon + 1);
    value.trim();
    if (name.equalsIgnoreCase("Content-Length")) contentLength = value.toInt();
    if (name.equalsIgnoreCase("Transfer-Encoding") && value.indexOf("chunked") >= 0) chunked = true;
  }
  if (code != 200) return "the download answered HTTP " + String(code);
  if (!chunked && contentLength >= 0 && (size_t)contentLength != order.size) {
    return "the download has another size than ordered";
  }
  String why;
  if (!updater_.begin(order.size, why)) return "cannot start the update: " + why;
  started_ = true;
  why = body(client, chunked, contentLength, order);
  if (why.length() > 0) updater_.abort();
  return why;
}

}  // namespace iotaps
#endif
