// The IoTAPS MQTT contract v1, without any board code: telemetry envelopes, status
// messages, commands, update orders, the saved connection and setup protocol 1's fields.
// See backend/src/iotaps/contracts (telemetry.py, presence.py, commands.py, firmware.py).
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <time.h>

// Constant text the library builds Strings from, kept in flash on the ESP8266, where a literal
// takes RAM (1.0.2; Core.cpp's TEXT() does the same).
#if defined(ESP8266)
#define IOTAPS_FLASH_TEXT(text) F(text)
#else
#define IOTAPS_FLASH_TEXT(text) text
#endif

namespace iotaps {
namespace protocol {

const int SCHEMA_VERSION = 1;
const size_t MAX_METRICS = 64;      // per envelope
const size_t MAX_ATTRIBUTES = 32;   // per envelope
const size_t MAX_ATTRIBUTE = 256;   // characters of a text attribute
const size_t MAX_KEY = 64;
const long long MAX_SAFE_INTEGER = 9007199254740991LL;  // 2^53 - 1: larger whole numbers go as decimals
const uint16_t HEARTBEAT_MIN_SECONDS = 10;
const uint16_t HEARTBEAT_MAX_SECONDS = 3600;
const size_t STATUS_BUFFER = 112;   // the longest status message is 104 bytes (IoTAPS accepts 256)
// Why a clean "offline" leaves (1.0.2): the console shows a restart or an update as such, and
// offline alerts wait (contracts/presence.py PLANNED_GAPS). Never in the will.
extern const char *const REASON_RESTART, *const REASON_UPDATE, *const REASON_SETUP, *const REASON_CONSOLE;
// The library's own command key (1.0.2, never a sketch's): the console's "Restore full power"
// after brownout restarts lowered the Wi-Fi's transmit power (contracts/system_metrics.py).
extern const char *const WIFI_POWER_KEY;
const time_t CLOCK_VALID_AFTER = 1700000000;  // 2023-11-14: earlier means "not set yet"

// A datastream key or attribute name: [A-Za-z_][A-Za-z0-9_.-]{0,63}.
bool validKey(const char *key);
// Text as the envelope accepts it: at most `limit` bytes, control characters other than tab
// and line breaks turned into spaces, and no broken UTF-8 character at the cut.
String cleanText(const String &text, size_t limit);
uint16_t clampHeartbeat(long seconds);

// {"schema_version":1,"state":"online","session":"...","heartbeat_s":120}, or "offline"
// without heartbeat_s, with "reason" when one is given (1.0.2).
void statusPayload(char *out, size_t size, bool online, const char *session, uint16_t heartbeatSeconds,
                   const char *reason = nullptr);

// A command on .../commands/<key>. Kind: 0 text, 1 boolean, 2 number (IoTAPSParam::Kind).
struct Command {
  String key, value;
  uint8_t kind = 0;
};
enum CommandResult : uint8_t { CommandOk, CommandCleared, CommandInvalid, CommandOtherKey };
// CommandCleared: an empty payload (IoTAPS cleared a retained command first).
CommandResult decodeCommand(const char *topic, const char *payload, size_t length, Command &out);

// An update order on .../ota. Returns "" when it can start, else the failure for ota_status.
struct OtaOrder {
  String id, version, url, sha256;
  size_t size = 0;
  // Up to two signatures of `signatures_v2` (1.0.2): the key ID and the signature in hex (128
  // digits). The v1 ones (`signatures`, the image only) are for older boards.
  String sigKey[2], sigHex[2];
  // The device type the image is for (`tpl_...`); empty: any.
  String templateId;
  // IoTAPS was asked for an image older than the board's firmware (1.0.2, signed in v2).
  bool downgrade = false;
};
bool parseOtaOrder(const char *payload, size_t length, OtaOrder &out, String &why);
// A trust bundle from IoTAPS (1.0.2; backend contracts/trust_bundle.py): roots for the
// broker's certificate, retained on TRUST_TOPIC for every board. The manifest names the bundle and
// carries the platform's signatures; the PEM itself comes in slices of TRUST_PART_BYTES on
// TRUST_TOPIC/1 to /4, so every message fits the board's MQTT buffer.
const char TRUST_TOPIC[] = "v1/trust";
const char TRUST_PARTS_FILTER[] = "v1/trust/+";
const size_t TRUST_PART_BYTES = 1536;
const size_t TRUST_MAX_PARTS = 4;
const size_t TRUST_MAX_BYTES = TRUST_PART_BYTES * TRUST_MAX_PARTS;
struct TrustManifest {
  long version = 0;
  char expires[11] = {0};  // YYYY-MM-DD (UTC): the last day the bundle is used
  size_t size = 0;         // bytes of PEM
  char sha256[65] = {0};   // of the PEM, lowercase hex
  uint8_t parts = 0;
  String sigKey[2], sigHex[2];  // up to two of `signatures`: key ID and Ed25519 signature in hex
};
// False for anything that is not a usable manifest; `why` is empty when the payload is not one at
// all (a cleared topic), else what is wrong with it.
bool parseTrustManifest(const char *payload, size_t length, TrustManifest &out, String &why);
// What the signatures cover: "iotaps-trust/1 <version> <expires> <sha256> <size>".
String trustSigningMessage(const TrustManifest &manifest);
// The slice a topic carries: "v1/trust/2" -> 2; 0 for any other topic.
uint8_t trustPartIndex(const char *topic);
// What the v2 signature covers (1.0.2): "iotaps-ota/2 <sha256> <size> <template_id or -> <update or
// downgrade> <version>" (backend/src/iotaps/api/firmware_signing.py `signing_message_v2`).
String otaSigningMessage(const OtaOrder &order);
// A firmware's version as IoTAPS compares them (contracts/firmware.py `firmware_version`): the
// first N.N or N.N.N (1 to 4 digits each) not preceded by a digit or a dot and not followed by a
// digit, so "my-sensor 1.4.2", "3.0+1a2b3c4d" and "v2.1-rc1" have one, "build 37" none.
bool firmwareVersion(const char *text, uint16_t out[3]);
// Whether `wanted` is older than the running `firmware` (1.0.2). False when either has no version,
// or the firmware is the library's own name ("iotaps-arduino 1.0.2": the sketch named none).
bool olderFirmware(const char *wanted, const char *firmware);
// "https://host[:port]/path" -> host, port, path; false for anything else.
bool splitHttpsUrl(const String &url, String &host, uint16_t &port, String &path);

// The connection the console sends over USB and the board keeps in flash.
struct Connection {
  String wifiSsid, wifiPassword, name, host, clientId, username, password, topic, caPem;
  uint16_t port = 0;
};
bool readConnection(JsonDocument &doc, Connection &c, bool needsSsid, String &why);
// Sketch-level #define IOTAPS_DEFAULT_HOST / _PORT / _ROOT_CA overrides, registered before
// setup() by IoTAPSDefines; empty / 0 falls back to Defaults.h.
void setDefaults(const char *host, uint16_t port, const char *rootCa);
const char *defaultHost();
uint16_t defaultPort();
const char *defaultRootCa();
// Device-ID login: username = client ID = deviceId, topics v1/d/<deviceId>/...
// v1/d/<deviceId>/..., and the host, port and roots given, or else sketch/Defaults.h defaults.
Connection deviceConnection(const char *deviceId, const char *secret, const char *host, uint16_t port, const char *rootCa);
// A short public ID (dev_7k2m9qx4hp) or a canonical UUID: what the console calls the device ID.
bool looksLikeDeviceId(const char *value);
void connectionJson(const Connection &c, JsonDocument &doc);
// v1/o/p/d/telemetry -> v1/o/p/d/<suffix>
String siblingTopic(const String &telemetryTopic, const char *suffix);

// One telemetry envelope. `attributes` may be null (no attributes in this one).
struct EnvelopeHeader {
  const char *bootId;
  unsigned long sequence;
  time_t now;  // sent_at only when the clock is valid
};
void buildEnvelope(JsonDocument &doc, const EnvelopeHeader &header, JsonObjectConst metrics, JsonObjectConst attributes);
// Writes a value as the envelope wants it (text cleaned, large integers as decimals).
void putBool(JsonObject target, const char *key, bool value);
void putInteger(JsonObject target, const char *key, long long value);
void putDecimal(JsonObject target, const char *key, double value);
void putText(JsonObject target, const char *key, const String &value);

// The HTTP Date header ("Fri, 23 Oct 2026 05:19:39 GMT") -> seconds since 1970; 0: no date.
time_t parseHttpDate(const char *value);
long daysFromCivil(int y, unsigned m, unsigned d);
void formatUtc(time_t now, char *out, size_t size);  // 2026-10-23T05:19:39Z
void formatUtcMs(unsigned long long epochMs, char *out, size_t size);  // 2026-10-23T05:19:39.250Z
// -- Events, metadata and local time ----------------------------------------------------------
const size_t MAX_EVENT_TEXT = 256;
// An event code: letters, digits and _, 1 to 50 characters.
bool validEventCode(const char *code);
// A metadata field: a lower case letter, then lower case letters, digits and _, at most 32.
bool validMetadataKey(const char *key);
// {"schema_version":1,"action":"log","code":"door_open","text":"...","measured_at":"..."}:
// `action` log, resolve or resolve_all (no code); measured_at only when `at` is a set clock.
String eventPayload(const char *action, const char *code, const char *text, time_t at);
// A POSIX TZ rule as IoTAPS sends it in the config ("CET-1CEST,M3.5.0,M10.5.0/3", "IST-5:30",
// "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0"): at `utc` (seconds since 1970), the offset from UTC
// in seconds (east of Greenwich positive) and whether daylight saving applies. false: a rule
// it cannot read (offset 0 then).
bool tzOffset(const char *rule, long long utc, long &offset, bool &dst);
// Days since 1970-01-01 -> year, month (1-12), day (1-31).
void civilFromDays(long days, int &y, unsigned &m, unsigned &d);
}  // namespace protocol
}  // namespace iotaps
