// The IoTAPS MQTT contract v1 (see Protocol.h).
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include "Protocol.h"

#include "Defaults.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace iotaps {
namespace protocol {

bool validKey(const char *key) {
  if (key == nullptr) return false;
  size_t length = strlen(key);
  if (length == 0 || length > MAX_KEY) return false;
  if (!(isalpha((unsigned char)key[0]) || key[0] == '_')) return false;
  for (size_t i = 1; i < length; i++) {
    char c = key[i];
    if (!(isalnum((unsigned char)c) || c == '_' || c == '.' || c == '-')) return false;
  }
  return true;
}

String cleanText(const String &text, size_t limit) {
  String out;
  out.reserve(text.length() < limit ? text.length() : limit);
  for (size_t i = 0; i < text.length() && out.length() < limit; i++) {
    char c = text[i];
    if ((unsigned char)c < 0x20 && c != '\t' && c != '\n' && c != '\r') c = ' ';
    if (c == 0x7f) c = ' ';
    out += c;
  }
  // Drop a trailing UTF-8 character the limit cut in two (or a broken one at the end).
  if (out.length() > 0) {
    int end = out.length();
    int start = end - 1;
    while (start > 0 && end - start < 4 && ((unsigned char)out[start] & 0xC0) == 0x80) start--;
    unsigned char lead = (unsigned char)out[start];
    if (lead >= 0x80) {
      int need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 0;
      if (need == 0 || end - start < need) out.remove(start);
    }
  }
  return out;
}

uint16_t clampHeartbeat(long seconds) {
  if (seconds < HEARTBEAT_MIN_SECONDS) return HEARTBEAT_MIN_SECONDS;
  if (seconds > HEARTBEAT_MAX_SECONDS) return HEARTBEAT_MAX_SECONDS;
  return (uint16_t)seconds;
}

void statusPayload(char *out, size_t size, bool online, const char *session, uint16_t heartbeatSeconds,
                   const char *reason) {
  if (online) {
    snprintf(out, size, "{\"schema_version\":1,\"state\":\"online\",\"session\":\"%s\",\"heartbeat_s\":%u}", session,
             (unsigned)clampHeartbeat(heartbeatSeconds));
    return;
  }
  // One format for both "offline"s (constant text takes RAM on the ESP8266).
  int used = snprintf(out, size, "{\"schema_version\":1,\"state\":\"offline\",\"session\":\"%s\"", session);
  if (used < 0 || (size_t)used >= size) return;
  if (reason != nullptr) {
    snprintf(out + used, size - used, ",\"reason\":\"%s\"}", reason);
  } else {
    snprintf(out + used, size - used, "}");
  }
}

const char *const REASON_RESTART = "restart";
const char *const REASON_UPDATE = "update";
const char *const REASON_SETUP = "setup";
const char *const REASON_CONSOLE = "console";
const char *const WIFI_POWER_KEY = "iotaps_wifi_power";

static bool endsWithKey(const char *topic, const char *key) {
  size_t topicLength = strlen(topic), keyLength = strlen(key);
  return topicLength > keyLength && topic[topicLength - keyLength - 1] == '/' &&
         strcmp(topic + topicLength - keyLength, key) == 0;
}

CommandResult decodeCommand(const char *topic, const char *payload, size_t length, Command &out) {
  if (length == 0) return CommandCleared;
  JsonDocument command;
  if (deserializeJson(command, payload, length) != DeserializationError::Ok) return CommandInvalid;
  if (!command["schema_version"].is<int>() || command["schema_version"].as<int>() != SCHEMA_VERSION) {
    return CommandInvalid;
  }
  const char *key = command["key"] | "";
  if (!validKey(key)) return CommandInvalid;
  if (!endsWithKey(topic, key)) return CommandOtherKey;
  JsonVariant value = command["value"];
  if (value.is<bool>()) {
    out.value = value.as<bool>() ? "1" : "0";
    out.kind = 1;
  } else if (value.is<const char *>()) {
    out.value = value.as<const char *>();
    out.kind = 0;
  } else if (value.is<long long>() || value.is<double>()) {
    String text;
    serializeJson(value, text);  // a whole number stays whole
    out.value = text;
    out.kind = 2;
  } else {
    return CommandInvalid;
  }
  out.key = key;
  return CommandOk;
}

bool splitHttpsUrl(const String &url, String &host, uint16_t &port, String &path) {
  if (!url.startsWith("https://")) return false;
  String rest = url.substring(8);
  int slash = rest.indexOf('/');
  host = slash < 0 ? rest : rest.substring(0, slash);
  path = slash < 0 ? String("/") : rest.substring(slash);
  port = 443;
  int at = host.indexOf('@');
  if (at >= 0) return false;  // no credentials in update links
  int colon = host.indexOf(':');
  if (colon >= 0) {
    long value = host.substring(colon + 1).toInt();
    if (value < 1 || value > 65535) return false;
    port = (uint16_t)value;
    host = host.substring(0, colon);
  }
  return host.length() > 0;
}

bool parseOtaOrder(const char *payload, size_t length, OtaOrder &order, String &why) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, length) != DeserializationError::Ok || doc["schema_version"].as<int>() != 1) {
    why = "";  // not an order: ignored, nothing reported
    return false;
  }
  order.id = doc["ota_id"] | "";
  order.version = doc["version"] | "";
  order.url = doc["url"] | "";
  order.sha256 = doc["sha256"] | "";
  order.size = doc["size"] | 0UL;
  order.templateId = doc["template_id"] | "";
  order.downgrade = doc["downgrade"] | false;
  uint8_t signatures = 0;
  for (JsonObjectConst item : doc["signatures_v2"].as<JsonArrayConst>()) {
    if (signatures == 2) break;
    order.sigKey[signatures] = item["key"] | "";
    order.sigHex[signatures] = item["sig"] | "";
    signatures++;
  }
  String host, path;
  uint16_t port;
  bool hexOk = order.sha256.length() == 64;
  for (size_t i = 0; hexOk && i < order.sha256.length(); i++) hexOk = isxdigit((unsigned char)order.sha256[i]) != 0;
  if (!splitHttpsUrl(order.url, host, port, path) || !hexOk || order.size == 0) {
    why = "failed: the update order is incomplete";
    return false;
  }
  why = "";
  return true;
}

String otaSigningMessage(const OtaOrder &order) {
  String sha = order.sha256;
  sha.toLowerCase();
  String message = IOTAPS_FLASH_TEXT("iotaps-ota/2 ");
  message += sha;
  message += ' ';
  message += String((unsigned long)order.size);
  message += ' ';
  if (order.templateId.length() > 0) {
    message += order.templateId;
  } else {
    message += '-';
  }
  message += ' ';
  if (order.downgrade) {
    message += IOTAPS_FLASH_TEXT("downgrade ");
  } else {
    message += IOTAPS_FLASH_TEXT("update ");
  }
  message += order.version;
  return message;
}

namespace {
// YYYY-MM-DD, digits where they belong (the calendar is the platform's to check).
bool isoDay(const char *text) {
  if (strlen(text) != 10 || text[4] != '-' || text[7] != '-') return false;
  for (size_t i = 0; i < 10; i++) {
    if (i != 4 && i != 7 && !isdigit((unsigned char)text[i])) return false;
  }
  return true;
}
}  // namespace

bool parseTrustManifest(const char *payload, size_t length, TrustManifest &out, String &why) {
  why = "";
  JsonDocument doc;
  if (length == 0 || deserializeJson(doc, payload, length) != DeserializationError::Ok) return false;
  if (doc["schema_version"].as<int>() != 1) return false;
  out.version = doc["version"] | 0L;
  snprintf(out.expires, sizeof(out.expires), "%s", (const char *)(doc["expires"] | ""));
  out.size = doc["size"] | 0UL;
  const char *sha = doc["sha256"] | "";
  bool shaFits = strlen(sha) == 64;
  for (size_t i = 0; shaFits && i < 64; i++) {
    shaFits = isxdigit((unsigned char)sha[i]) != 0;
    out.sha256[i] = (char)tolower((unsigned char)sha[i]);
  }
  int givenParts = doc["parts"] | 0;
  out.parts = givenParts > 0 && givenParts <= (int)TRUST_MAX_PARTS ? (uint8_t)givenParts : 0;
  uint8_t signatures = 0;
  for (JsonObjectConst item : doc["signatures"].as<JsonArrayConst>()) {
    if (signatures == 2) break;
    out.sigKey[signatures] = item["key"] | "";
    out.sigHex[signatures] = item["sig"] | "";
    signatures++;
  }
  size_t parts = (out.size + TRUST_PART_BYTES - 1) / TRUST_PART_BYTES;
  if (out.version < 1 || !isoDay(out.expires) || !shaFits || out.size == 0 || out.size > TRUST_MAX_BYTES ||
      out.parts != parts) {
    why = IOTAPS_FLASH_TEXT("the trust bundle's manifest is incomplete");
    return false;
  }
  return true;
}

String trustSigningMessage(const TrustManifest &manifest) {
  char message[112];
  snprintf(message, sizeof(message), "iotaps-trust/1 %ld %s %s %lu", manifest.version, manifest.expires, manifest.sha256,
           (unsigned long)manifest.size);
  return String(message);
}

uint8_t trustPartIndex(const char *topic) {
  size_t prefix = sizeof(TRUST_TOPIC) - 1;
  if (topic == nullptr || strncmp(topic, TRUST_TOPIC, prefix) != 0 || topic[prefix] != '/') return 0;
  const char *index = topic + prefix + 1;
  if (index[0] < '1' || index[0] > '0' + (char)TRUST_MAX_PARTS || index[1] != '\0') return 0;
  return (uint8_t)(index[0] - '0');
}

namespace {
bool digit(char c) { return c >= '0' && c <= '9'; }
// A run of 1 to 4 digits at text[at]: its value, and where it ends; false for none or a longer one.
bool number(const char *text, size_t &at, uint16_t &value) {
  size_t start = at;
  value = 0;
  while (digit(text[at])) value = (uint16_t)(value * 10 + (text[at++] - '0'));
  return at > start && at - start <= 4;
}
}  // namespace

bool firmwareVersion(const char *text, uint16_t out[3]) {
  if (text == nullptr) return false;
  for (size_t i = 0; text[i] != '\0'; i++) {
    if (!digit(text[i]) || (i > 0 && (digit(text[i - 1]) || text[i - 1] == '.'))) continue;
    size_t at = i;
    uint16_t major, minor, patch = 0;
    if (!number(text, at, major) || text[at] != '.') continue;
    at++;
    if (!number(text, at, minor)) continue;
    if (text[at] == '.') {
      size_t third = at + 1;
      uint16_t value;
      if (number(text, third, value)) patch = value;
    }
    out[0] = major, out[1] = minor, out[2] = patch;
    return true;
  }
  return false;
}

bool olderFirmware(const char *wanted, const char *firmware) {
  if (firmware == nullptr) return false;
  // The name this library gives a sketch that names none ("iotaps-arduino 1.0.2"): the library's
  // version, not the sketch's. (The platform also knows the link and older libraries' names.)
  const char *name = "iotaps-arduino ";
  size_t i = 0;
  while (name[i] != '\0' && tolower((unsigned char)firmware[i]) == name[i]) i++;
  if (name[i] == '\0') return false;
  // The platform keeps the first 64 characters of the firmware attribute.
  char running[65];
  strncpy(running, firmware, sizeof(running) - 1);
  running[sizeof(running) - 1] = '\0';
  uint16_t want[3], have[3];
  if (!firmwareVersion(wanted, want) || !firmwareVersion(running, have)) return false;
  for (int i = 0; i < 3; i++) {
    if (want[i] != have[i]) return want[i] < have[i];
  }
  return false;
}

namespace {
// Constant-initialized so IoTAPSDefines constructors in sketch translation units can populate
// these safely before setup() regardless of static initialization order.
const char *sketchDefaultHost = nullptr;
uint16_t sketchDefaultPort = 0;
const char *sketchDefaultRootCa = nullptr;
}  // namespace

void setDefaults(const char *host, uint16_t port, const char *rootCa) {
  if (host != nullptr && host[0] != '\0') sketchDefaultHost = host;
  if (port != 0) sketchDefaultPort = port;
  if (rootCa != nullptr && rootCa[0] != '\0') sketchDefaultRootCa = rootCa;
}

const char *defaultHost() { return sketchDefaultHost != nullptr ? sketchDefaultHost : IOTAPS_DEFAULT_HOST; }
uint16_t defaultPort() { return sketchDefaultPort != 0 ? sketchDefaultPort : (uint16_t)IOTAPS_DEFAULT_PORT; }
const char *defaultRootCa() { return sketchDefaultRootCa != nullptr ? sketchDefaultRootCa : IOTAPS_DEFAULT_ROOT_CA; }

Connection deviceConnection(const char *deviceId, const char *secret, const char *host, uint16_t port, const char *rootCa) {
  Connection c;
  c.host = (host != nullptr && host[0] != '\0') ? host : defaultHost();
  c.port = port != 0 ? port : defaultPort();
  c.clientId = deviceId;
  c.username = deviceId;
  c.password = secret;
  c.topic = String("v1/d/") + deviceId + "/telemetry";
  c.caPem = (rootCa != nullptr && rootCa[0] != '\0') ? rootCa : defaultRootCa();
  c.name = deviceId;
  return c;
}

namespace {
bool isCrockford(char ch) {
  return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z' && ch != 'i' && ch != 'l' && ch != 'o' && ch != 'u');
}
bool isUuid(const char *value) {
  for (int i = 0; i < 36; i++) {
    char ch = value[i];
    bool dash = i == 8 || i == 13 || i == 18 || i == 23;
    if (dash ? ch != '-' : !((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
  }
  return value[36] == '\0';
}
}  // namespace

bool looksLikeDeviceId(const char *value) {
  if (value == nullptr || value[0] == '\0') return false;
  if (strlen(value) == 36) return isUuid(value);
  int prefix = 0;
  while (value[prefix] >= 'a' && value[prefix] <= 'z' && prefix < 6) prefix++;
  if (prefix < 1 || prefix > 5 || value[prefix] != '_') return false;
  const char *rest = value + prefix + 1;
  size_t length = strlen(rest);
  if (length < 8 || length > 16) return false;
  for (size_t i = 0; i < length; i++) {
    if (!isCrockford(rest[i])) return false;
  }
  return true;
}

// Setup protocol 2 (Library v1): only the device ID and the secret, plus the Wi-Fi when the
// board needs it. The broker's host, port and roots may come too; else Defaults.h fills them.
bool readDeviceLogin(JsonDocument &doc, Connection &c, bool needsSsid, String &why) {
  const char *id = doc["device_id"] | "";
  const char *secret = doc["secret"] | "";
  if (needsSsid && (doc["wifi_ssid"] | "")[0] == '\0') {
    why = "wifi_ssid is missing";
    return false;
  }
  if (!looksLikeDeviceId(id)) {
    why = "device_id is not a device ID";
    return false;
  }
  if (secret[0] == '\0') {
    why = "secret is missing";
    return false;
  }
  long port = doc["mqtt_port"] | 0L;
  if (port < 0 || port > 65535) {
    why = "mqtt_port is not a port number";
    return false;
  }
  c = deviceConnection(id, secret, doc["mqtt_host"] | "", (uint16_t)port, doc["ca_pem"] | "");
  c.wifiSsid = doc["wifi_ssid"] | "";
  c.wifiPassword = doc["wifi_password"] | "";
  const char *name = doc["name"] | "";
  if (name[0] != '\0') c.name = name;
  return true;
}

bool readConnection(JsonDocument &doc, Connection &c, bool needsSsid, String &why) {
  if ((doc["proto"] | 1) == 2 || (doc["device_id"].is<const char *>() && !doc["client_id"].is<const char *>())) {
    return readDeviceLogin(doc, c, needsSsid, why);
  }
  const char *required[] = {"mqtt_host", "client_id", "username", "password", "topic", "ca_pem"};
  if (needsSsid && (doc["wifi_ssid"] | "")[0] == '\0') {
    why = "wifi_ssid is missing";
    return false;
  }
  for (const char *name : required) {
    const char *value = doc[name] | "";
    if (value[0] == '\0') {
      why = String(name) + " is missing";
      return false;
    }
  }
  long port = doc["mqtt_port"] | 0L;
  String topic = doc["topic"] | "";
  if (port < 1 || port > 65535) {
    why = "mqtt_port is not a port number";
    return false;
  }
  if (!topic.endsWith("/telemetry")) {
    why = "topic is not a telemetry topic";
    return false;
  }
  c.wifiSsid = doc["wifi_ssid"] | "";
  c.wifiPassword = doc["wifi_password"] | "";
  c.host = doc["mqtt_host"] | "";
  c.port = (uint16_t)port;
  c.clientId = doc["client_id"] | "";
  c.username = doc["username"] | "";
  c.password = doc["password"] | "";
  c.topic = topic;
  c.caPem = doc["ca_pem"] | "";
  c.name = doc["name"] | "";
  if (c.name.length() == 0) c.name = c.clientId;
  return true;
}

void connectionJson(const Connection &c, JsonDocument &doc) {
  doc["wifi_ssid"] = c.wifiSsid;
  doc["wifi_password"] = c.wifiPassword;
  doc["name"] = c.name;
  doc["mqtt_host"] = c.host;
  doc["mqtt_port"] = c.port;
  doc["client_id"] = c.clientId;
  doc["username"] = c.username;
  doc["password"] = c.password;
  doc["topic"] = c.topic;
  doc["ca_pem"] = c.caPem;
}

String siblingTopic(const String &telemetryTopic, const char *suffix) {
  const char tail[] = "/telemetry";
  if (!telemetryTopic.endsWith(tail)) return telemetryTopic;
  return telemetryTopic.substring(0, telemetryTopic.length() - (sizeof(tail) - 1)) + "/" + suffix;
}

void formatUtc(time_t now, char *out, size_t size) {
  struct tm utc;
  gmtime_r(&now, &utc);
  strftime(out, size, "%Y-%m-%dT%H:%M:%SZ", &utc);
}

void formatUtcMs(unsigned long long epochMs, char *out, size_t size) {
  time_t seconds = (time_t)(epochMs / 1000ULL);
  unsigned millis = (unsigned)(epochMs % 1000ULL);
  struct tm utc;
  gmtime_r(&seconds, &utc);
  char whole[24];
  strftime(whole, sizeof(whole), "%Y-%m-%dT%H:%M:%S", &utc);
  snprintf(out, size, "%s.%03uZ", whole, millis);
}

void buildEnvelope(JsonDocument &doc, const EnvelopeHeader &header, JsonObjectConst metrics, JsonObjectConst attributes) {
  doc.clear();
  char messageId[40];
  snprintf(messageId, sizeof(messageId), "%s-%lu", header.bootId, header.sequence);
  doc["schema_version"] = SCHEMA_VERSION;
  doc["message_id"] = messageId;
  if (header.now >= CLOCK_VALID_AFTER) {
    char sentAt[25];
    formatUtc(header.now, sentAt, sizeof(sentAt));
    doc["sent_at"] = sentAt;
  }
  doc["sequence"] = header.sequence;
  doc["metrics"] = metrics;
  if (!attributes.isNull()) doc["attributes"] = attributes;
}

void putBool(JsonObject target, const char *key, bool value) { target[key] = value; }

void putInteger(JsonObject target, const char *key, long long value) {
  if (value > MAX_SAFE_INTEGER || value < -MAX_SAFE_INTEGER) {
    target[key] = (double)value;  // IoTAPS refuses whole numbers beyond 2^53
  } else {
    target[key] = value;
  }
}

void putDecimal(JsonObject target, const char *key, double value) { target[key] = value; }

void putText(JsonObject target, const char *key, const String &value) { target[key] = cleanText(value, 1024); }

long daysFromCivil(int y, unsigned m, unsigned d) {
  // Days since 1970-01-01 of a proleptic Gregorian date (the era-based civil calendar method).
  y -= m <= 2;
  const long era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (long)doe - 719468;
}

time_t parseHttpDate(const char *value) {
  static const char MONTHS[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  int day = 0, year = 0, hour = 0, minute = 0, second = 0;
  char month[4] = {0};
  const char *comma = strchr(value, ',');
  const char *text = comma != nullptr ? comma + 1 : value;
  if (sscanf(text, " %d %3s %d %d:%d:%d", &day, month, &year, &hour, &minute, &second) != 6) return 0;
  const char *found = strstr(MONTHS, month);
  if (found == nullptr || strlen(month) != 3 || (found - MONTHS) % 3 != 0) return 0;
  if (day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60 || year < 1970) return 0;
  unsigned m = (unsigned)((found - MONTHS) / 3 + 1);
  return (time_t)(daysFromCivil(year, m, (unsigned)day) * 86400LL + hour * 3600L + minute * 60L + second);
}

// -- Events, metadata and local time ----------------------------------------------------------

bool validEventCode(const char *code) {
  if (code == nullptr || code[0] == '\0') return false;
  size_t n = 0;
  for (const char *c = code; *c; c++, n++) {
    if (n >= 50 || !(isalnum((unsigned char)*c) || *c == '_')) return false;
  }
  return true;
}

bool validMetadataKey(const char *key) {
  if (key == nullptr || !(key[0] >= 'a' && key[0] <= 'z')) return false;
  size_t n = 0;
  for (const char *c = key; *c; c++, n++) {
    if (n >= 32 || !((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_')) return false;
  }
  return true;
}

String eventPayload(const char *action, const char *code, const char *text, time_t at) {
  JsonDocument doc;
  doc["schema_version"] = SCHEMA_VERSION;
  doc["action"] = action;
  if (code != nullptr) doc["code"] = code;
  if (text != nullptr && text[0] != '\0') doc["text"] = cleanText(String(text), MAX_EVENT_TEXT);
  if (at >= CLOCK_VALID_AFTER) {
    char measured[25];
    formatUtc(at, measured, sizeof(measured));
    doc["measured_at"] = measured;
  }
  String out;
  serializeJson(doc, out);
  return out;
}

void civilFromDays(long days, int &y, unsigned &m, unsigned &d) {
  // The inverse of daysFromCivil (the same era-based method).
  days += 719468;
  const long era = (days >= 0 ? days : days - 146096) / 146097;
  const unsigned doe = (unsigned)(days - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp < 10 ? mp + 3 : mp - 9;
  y = (int)(yoe + era * 400) + (m <= 2);
}

namespace {

// A zone abbreviation: three or more letters, or anything between < and >.
bool skipName(const char *&p) {
  if (*p == '<') {
    const char *end = strchr(p, '>');
    if (end == nullptr || end - p < 2) return false;
    p = end + 1;
    return true;
  }
  const char *start = p;
  while (isalpha((unsigned char)*p)) p++;
  return p - start >= 3;
}

// [+|-]hh[:mm[:ss]] -> seconds; hours up to 167 (rule times may run past a day).
bool readClock(const char *&p, long &seconds) {
  int sign = 1;
  if (*p == '+' || *p == '-') sign = *p++ == '-' ? -1 : 1;
  if (!isdigit((unsigned char)*p)) return false;
  long parts[3] = {0, 0, 0};
  for (int i = 0; i < 3; i++) {
    if (i > 0) {
      if (*p != ':') break;
      p++;
      if (!isdigit((unsigned char)*p)) return false;
    }
    long value = 0;
    int digits = 0;
    while (isdigit((unsigned char)*p) && digits < 3) {
      value = value * 10 + (*p++ - '0');
      digits++;
    }
    parts[i] = value;
  }
  if (parts[0] > 167 || parts[1] > 59 || parts[2] > 59) return false;
  seconds = sign * (parts[0] * 3600L + parts[1] * 60L + parts[2]);
  return true;
}

struct TzDate {
  char kind = 'M';  // 'M' month.week.day, 'J' Julian 1-365 without Feb 29, 'D' 0-365 with it
  int month = 0, week = 0, weekday = 0, day = 0;
  long at = 7200;  // seconds after local midnight (02:00 unless said)
};

long readNumber(const char *&p) {
  long value = 0;
  while (isdigit((unsigned char)*p)) value = value * 10 + (*p++ - '0');
  return value;
}

bool readDate(const char *&p, TzDate &out) {
  if (*p == 'M') {
    p++;
    out.kind = 'M';
    out.month = (int)readNumber(p);
    if (*p++ != '.') return false;
    out.week = (int)readNumber(p);
    if (*p++ != '.') return false;
    if (!isdigit((unsigned char)*p)) return false;
    out.weekday = (int)readNumber(p);
    if (out.month < 1 || out.month > 12 || out.week < 1 || out.week > 5 || out.weekday > 6) return false;
  } else if (*p == 'J') {
    p++;
    out.kind = 'J';
    out.day = (int)readNumber(p);
    if (out.day < 1 || out.day > 365) return false;
  } else if (isdigit((unsigned char)*p)) {
    out.kind = 'D';
    out.day = (int)readNumber(p);
    if (out.day > 365) return false;
  } else {
    return false;
  }
  if (*p == '/') {
    p++;
    if (!readClock(p, out.at)) return false;
  }
  return true;
}

bool leapYear(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

// The local day (days since 1970) the date falls on in year `y`.
long dateIn(int y, const TzDate &date) {
  if (date.kind == 'J') {
    long day = date.day - 1;  // Feb 29 is never counted
    if (leapYear(y) && day >= 59) day++;
    return daysFromCivil(y, 1, 1) + day;
  }
  if (date.kind == 'D') return daysFromCivil(y, 1, 1) + date.day;
  static const uint8_t LENGTHS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  long first = daysFromCivil(y, (unsigned)date.month, 1);
  int firstWeekday = (int)(((first % 7) + 11) % 7);  // 0 Sunday; 1970-01-01 was a Thursday
  int day = 1 + (date.weekday - firstWeekday + 7) % 7 + (date.week - 1) * 7;
  int length = LENGTHS[date.month - 1] + (date.month == 2 && leapYear(y) ? 1 : 0);
  while (day > length) day -= 7;  // week 5: the last such weekday
  return first + day - 1;
}

long floorDiv(long long a, long b) {
  long long q = a / b;
  if ((a % b != 0) && ((a < 0) != (b < 0))) q--;
  return (long)q;
}

}  // namespace

bool tzOffset(const char *rule, long long utc, long &offset, bool &dst) {
  offset = 0;
  dst = false;
  if (rule == nullptr) return false;
  const char *p = rule;
  long stdOffset = 0, dstOffset = 0;
  if (!skipName(p) || !readClock(p, stdOffset)) return false;
  stdOffset = -stdOffset;  // POSIX counts west of Greenwich as positive
  offset = stdOffset;
  if (*p == '\0') return true;
  if (!skipName(p)) return false;
  dstOffset = stdOffset + 3600;
  if (*p != ',' && *p != '\0') {
    if (!readClock(p, dstOffset)) return false;
    dstOffset = -dstOffset;
  }
  TzDate start, end;
  if (*p == '\0') {
    // No rule: the United States' (what POSIX leaves to the system; rare in IoTAPS's zones).
    start.month = 3, start.week = 2, end.month = 11, end.week = 1;
  } else {
    if (*p++ != ',' || !readDate(p, start) || *p++ != ',' || !readDate(p, end) || *p != '\0') {
      offset = stdOffset;
      return false;
    }
  }
  int y;
  unsigned m, d;
  civilFromDays(floorDiv(utc + stdOffset, 86400), y, m, d);
  // Start is in standard time, end in daylight time; both as UTC instants of the local year.
  long long begins = (long long)dateIn(y, start) * 86400LL + start.at - stdOffset;
  long long ends = (long long)dateIn(y, end) * 86400LL + end.at - dstOffset;
  dst = begins < ends ? (utc >= begins && utc < ends) : !(utc >= ends && utc < begins);
  offset = dst ? dstOffset : stdOffset;
  return true;
}

}  // namespace protocol
}  // namespace iotaps
#endif
