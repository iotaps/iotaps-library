// The setup page's HTTP (1.0.2): see PortalHttp.h.
#if !defined(__AVR__) && !defined(IOTAPS_LINK)
#include "PortalHttp.h"

#include <stdio.h>
#include <string.h>

#include <new>

#include "PortalPage.h"
#include "Protocol.h"

namespace iotaps {

namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

bool sameName(const char *a, const char *b) {
  for (; *a && *b; a++, b++) {
    if (lower(*a) != lower(*b)) return false;
  }
  return *a == *b;
}

bool startsWithName(const char *text, const char *prefix) {
  for (; *prefix; text++, prefix++) {
    if (lower(*text) != lower(*prefix)) return false;
  }
  return true;
}

int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  c = lower(c);
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

// The paths phones and computers check for a captive portal, when they come with the board's own
// address (with another host every request is one).
const char *const PROBE_PATHS[] = {"/generate_204", "/gen_204", "/hotspot-detect.html", "/connecttest.txt", "/ncsi.txt"};

}  // namespace

// -- The request -------------------------------------------------------------------------------

void PortalRequest::reset() {
  status_ = Reading;
  method_ = Other;
  sawRequestLine_ = inBody_ = lineTooLong_ = wantsJson_ = false;
  total_ = lineLength_ = bodyLength_ = contentLength_ = 0;
  path_[0] = host_[0] = body_[0] = '\0';
}

PortalRequest::Status PortalRequest::feed(const char *data, size_t length) {
  for (size_t i = 0; i < length && status_ == Reading; i++) {
    if (++total_ > MAX_REQUEST) {
      status_ = TooLarge;
      break;
    }
    char c = data[i];
    if (inBody_) {
      body_[bodyLength_++] = c;
      if (bodyLength_ == contentLength_) {
        body_[bodyLength_] = '\0';
        status_ = Complete;
      }
      continue;
    }
    if (c == '\n') {
      takeLine();
      lineLength_ = 0;
      lineTooLong_ = false;
    } else if (lineLength_ < MAX_LINE - 1) {
      line_[lineLength_++] = c;
    } else {
      lineTooLong_ = true;
    }
  }
  return status_;
}

void PortalRequest::takeLine() {
  if (lineLength_ > 0 && line_[lineLength_ - 1] == '\r') lineLength_--;
  line_[lineLength_] = '\0';
  if (!sawRequestLine_) {
    if (lineLength_ == 0 && !lineTooLong_) return;  // a blank line before the request line is allowed
    sawRequestLine_ = true;
    takeRequestLine();
    return;
  }
  if (lineLength_ == 0 && !lineTooLong_) {  // the end of the headers
    if (method_ == Post && contentLength_ > 0) {
      if (contentLength_ > MAX_BODY) {
        status_ = TooLarge;
      } else {
        inBody_ = true;
      }
      return;
    }
    status_ = Complete;
    return;
  }
  if (lineTooLong_) return;  // a long header (a cookie) is none the page reads
  char *colon = strchr(line_, ':');
  if (colon == nullptr) {
    status_ = Bad;
    return;
  }
  *colon = '\0';
  char *value = colon + 1;
  while (*value == ' ' || *value == '\t') value++;
  char *end = value + strlen(value);
  while (end > value && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
  if (sameName(line_, "Host")) {
    size_t n = strlen(value);
    if (n >= sizeof(host_)) n = sizeof(host_) - 1;
    memcpy(host_, value, n);
    host_[n] = '\0';
  } else if (sameName(line_, "Content-Length")) {
    if (*value == '\0') {
      status_ = Bad;
      return;
    }
    size_t n = 0;
    for (const char *c = value; *c; c++) {
      if (*c < '0' || *c > '9') {
        status_ = Bad;
        return;
      }
      if (n <= MAX_REQUEST) n = n * 10 + (size_t)(*c - '0');  // anything larger is too large anyway
    }
    contentLength_ = n;
  } else if (sameName(line_, "Accept")) {
    wantsJson_ = strstr(value, "application/json") != nullptr;
  } else if (sameName(line_, "Transfer-Encoding")) {
    status_ = Bad;  // a chunked body: the page never sends one
  }
}

// METHOD SP target SP HTTP/x.y
void PortalRequest::takeRequestLine() {
  if (lineTooLong_) {
    status_ = TooLarge;
    return;
  }
  char *gap = strchr(line_, ' ');
  if (gap == nullptr) {
    status_ = Bad;
    return;
  }
  *gap = '\0';
  const char *target = gap + 1;
  char *version = strchr(gap + 1, ' ');
  if (version == nullptr || strncmp(version + 1, "HTTP/", 5) != 0) {
    status_ = Bad;
    return;
  }
  *version = '\0';
  method_ = strcmp(line_, "GET") == 0 ? Get : strcmp(line_, "HEAD") == 0 ? Head : strcmp(line_, "POST") == 0 ? Post : Other;
  // The absolute form a client may send ("http://host/path"): its path.
  if (startsWithName(target, "http://")) {
    const char *slash = strchr(target + 7, '/');
    target = slash != nullptr ? slash : "/";
  }
  if (target[0] != '/') {
    status_ = Bad;
    return;
  }
  size_t n = strcspn(target, "?#");
  if (n >= sizeof(path_)) n = sizeof(path_) - 1;
  memcpy(path_, target, n);
  path_[n] = '\0';
}

// -- Routes and fields -------------------------------------------------------------------------

PortalRoute portalRoute(const PortalRequest &request, const char *ours) {
  const char *host = request.host();
  size_t hostLength = strcspn(host, ":");
  if (hostLength > 0 && (strlen(ours) != hostLength || strncmp(host, ours, hostLength) != 0)) return PortalRoute::Probe;
  const char *path = request.path();
  for (const char *probe : PROBE_PATHS) {
    if (strcmp(path, probe) == 0) return PortalRoute::Probe;
  }
  bool get = request.method() == PortalRequest::Get || request.method() == PortalRequest::Head;
  bool post = request.method() == PortalRequest::Post;
  if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) return get ? PortalRoute::Page : PortalRoute::BadMethod;
  if (strcmp(path, "/status.json") == 0) return get ? PortalRoute::Status : PortalRoute::BadMethod;
  if (strcmp(path, "/info.json") == 0) return get ? PortalRoute::Info : PortalRoute::BadMethod;
  if (strcmp(path, "/scan.json") == 0) return get ? PortalRoute::Scan : PortalRoute::BadMethod;
  if (strcmp(path, "/save") == 0) return post ? PortalRoute::Save : PortalRoute::BadMethod;
  if (strcmp(path, "/rescan") == 0) return post ? PortalRoute::Rescan : PortalRoute::BadMethod;
  return PortalRoute::NotFound;
}

String portalFormValue(const char *body, size_t length, const char *name) {
  size_t nameLength = strlen(name);
  size_t at = 0;
  while (at < length) {
    size_t end = at;
    while (end < length && body[end] != '&') end++;
    if (end - at > nameLength && body[at + nameLength] == '=' && strncmp(body + at, name, nameLength) == 0) {
      String out;
      for (size_t i = at + nameLength + 1; i < end; i++) {
        char c = body[i];
        if (c == '+') {
          out += ' ';
          continue;
        }
        if (c == '%' && i + 2 < end) {
          int high = hexValue(body[i + 1]), low = hexValue(body[i + 2]);
          if (high >= 0 && low >= 0) {
            out += (char)(high * 16 + low);
            i += 2;
            continue;
          }
        }
        out += c;
      }
      return out;
    }
    at = end + 1;
  }
  return String();
}

void portalSaveFields(const PortalRequest &request, String &ssid, String &password, String &code) {
  ssid = portalFormValue(request.body(), request.bodyLength(), "ssid");
  password = portalFormValue(request.body(), request.bodyLength(), "password");
  code = portalFormValue(request.body(), request.bodyLength(), "code");
}

// Written here: a document would cost the page's flash more than these few lines.
void portalJsonString(String &out, const char *text) {
  out += '"';
  for (const char *c = text != nullptr ? text : ""; *c; c++) {
    unsigned char ch = (unsigned char)*c;
    if (ch == '"' || ch == '\\') {
      out += '\\';
      out += (char)ch;
    } else if (ch < 0x20) {
      char escaped[7];
      snprintf(escaped, sizeof(escaped), "\\u%04x", ch);
      out += escaped;
    } else {
      out += (char)ch;
    }
  }
  out += '"';
}

namespace {

// ,"name":"text"
void jsonField(String &out, const char *name, const char *text) {
  out += ',';
  portalJsonString(out, name);
  out += ':';
  portalJsonString(out, text);
}

}  // namespace

void portalStatusJson(const SetupAnswer &answer, String &out) {
  out = IOTAPS_FLASH_TEXT("{\"state\":");
  portalJsonString(out, setupStateName(answer.state));
  jsonField(out, "message", answer.message);
  if (answer.ssid != nullptr && answer.ssid[0] != '\0') jsonField(out, "ssid", answer.ssid);
  if (answer.state == SetupState::Locked) {
    out += IOTAPS_FLASH_TEXT(",\"wait_s\":");
    out += answer.waitS;
  }
  if (answer.ip != nullptr && answer.ip[0] != '\0') jsonField(out, "ip", answer.ip);
  out += '}';
}

void portalInfoJson(const SetupInfo &info, String &out) {
  out = IOTAPS_FLASH_TEXT("{\"device\":");
  portalJsonString(out, info.device);
  jsonField(out, "name", info.name);
  jsonField(out, "chip", info.chip);
  jsonField(out, "firmware", info.firmware);
  jsonField(out, "sdk", info.sdk);
  jsonField(out, "hotspot", info.hotspot);
  out += '}';
}

void portalHtmlEscape(const char *text, String &out) {
  for (const char *c = text; *c; c++) {
    switch (*c) {
      case '&': out += IOTAPS_FLASH_TEXT("&amp;"); break;
      case '<': out += IOTAPS_FLASH_TEXT("&lt;"); break;
      case '>': out += IOTAPS_FLASH_TEXT("&gt;"); break;
      case '"': out += IOTAPS_FLASH_TEXT("&quot;"); break;
      case '\'': out += IOTAPS_FLASH_TEXT("&#39;"); break;
      default: out += *c;
    }
  }
}

int portalAnswerStatus(SetupState state) {
  switch (state) {
    case SetupState::Ready:
    case SetupState::Checking:
    case SetupState::Connecting: return 202;
    case SetupState::Saved: return 200;
    case SetupState::Locked: return 429;
    default: return 400;
  }
}

// -- The hotspot's DNS ---------------------------------------------------------------------------

size_t portalDnsAnswer(uint8_t *packet, size_t length, size_t capacity, const uint8_t ip[4]) {
  const size_t HEADER = 12;
  if (length < HEADER + 5 || length > PORTAL_DNS_MAX) return 0;
  // A query (QR 0), the standard opcode, one question; answers and authorities in a query are wrong.
  if ((packet[2] & 0xF8) != 0) return 0;
  if (packet[4] != 0 || packet[5] != 1 || packet[6] != 0 || packet[7] != 0 || packet[8] != 0 || packet[9] != 0) return 0;
  // The question's name: labels of 1 to 63 bytes, at most 255 in all, ending with 0 (no pointers).
  size_t at = HEADER;
  while (true) {
    if (at >= length) return 0;
    uint8_t label = packet[at];
    if (label == 0) break;
    if (label > 63 || at + 1 + label > length || at + 1 + label - HEADER > 255) return 0;
    at += 1 + label;
  }
  size_t question = at + 1 + 4;  // the name's end, its type and class
  if (question > length) return 0;
  uint16_t type = (uint16_t)(packet[at + 1] << 8 | packet[at + 2]);
  uint16_t klass = (uint16_t)(packet[at + 3] << 8 | packet[at + 4]);
  bool address = klass == 1 && (type == 1 || type == 255);  // IN, A or ANY
  size_t answer = question + (address ? 16 : 0);
  if (answer > capacity) return 0;
  packet[2] = (uint8_t)(0x84 | (packet[2] & 0x01));  // a response, authoritative, the same RD
  packet[3] = 0;                                     // no recursion offered; NOERROR
  packet[7] = address ? 1 : 0;                       // answers
  packet[11] = 0;                                    // the query's additional records (EDNS) go
  packet[10] = 0;
  if (address) {
    uint8_t *out = packet + question;
    // The question's name (a pointer to offset 12), A, IN, the TTL, 4 bytes of address.
    const uint8_t record[12] = {0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, (uint8_t)(PORTAL_DNS_TTL_S >> 24), (uint8_t)(PORTAL_DNS_TTL_S >> 16),
                                (uint8_t)(PORTAL_DNS_TTL_S >> 8), (uint8_t)PORTAL_DNS_TTL_S, 0x00, 0x04};
    memcpy(out, record, sizeof(record));
    memcpy(out + 12, ip, 4);
  }
  return answer;
}

// -- The response ------------------------------------------------------------------------------

void PortalResponse::start(int status, Type type) {
  status_ = status;
  type_ = type;
  location_ = "";
  text_ = "";
  head_ = "";
  count_ = at_ = 0;
  offset_ = 0;
  headOnly_ = headMade_ = gzip_ = false;
}

void PortalResponse::location(const char *url) { location_ = url; }

void PortalResponse::addFlash(const char *data, size_t length) {
  if (count_ < 3) pieces_[count_++] = {data, length, true};
}

void PortalResponse::addText(const String &text) {
  if (count_ >= 3) return;
  text_ = text;
  pieces_[count_++] = {nullptr, text_.length(), false};
}

void PortalResponse::makeHead() {
  size_t length = 0;
  for (uint8_t i = 0; i < count_; i++) length += pieces_[i].length;
  head_ = IOTAPS_FLASH_TEXT("HTTP/1.1 ");
  head_ += status_;
  switch (status_) {
    case 200: head_ += IOTAPS_FLASH_TEXT(" OK"); break;
    case 202: head_ += IOTAPS_FLASH_TEXT(" Accepted"); break;
    case 302: head_ += IOTAPS_FLASH_TEXT(" Found"); break;
    case 400: head_ += IOTAPS_FLASH_TEXT(" Bad Request"); break;
    case 404: head_ += IOTAPS_FLASH_TEXT(" Not Found"); break;
    case 405: head_ += IOTAPS_FLASH_TEXT(" Method Not Allowed"); break;
    case 413: head_ += IOTAPS_FLASH_TEXT(" Content Too Large"); break;
    case 429: head_ += IOTAPS_FLASH_TEXT(" Too Many Requests"); break;
    default: head_ += IOTAPS_FLASH_TEXT(" Error");
  }
  head_ += IOTAPS_FLASH_TEXT("\r\n");
  switch (type_) {
    case Html: head_ += IOTAPS_FLASH_TEXT("Content-Type: text/html; charset=utf-8\r\n"); break;
    case Json: head_ += IOTAPS_FLASH_TEXT("Content-Type: application/json\r\n"); break;
    case Text: head_ += IOTAPS_FLASH_TEXT("Content-Type: text/plain; charset=utf-8\r\n"); break;
    case None: break;
  }
  if (gzip_) head_ += IOTAPS_FLASH_TEXT("Content-Encoding: gzip\r\n");
  if (location_.length() > 0) {
    head_ += IOTAPS_FLASH_TEXT("Location: ");
    head_ += location_;
    head_ += IOTAPS_FLASH_TEXT("\r\n");
  }
  head_ += IOTAPS_FLASH_TEXT("Content-Length: ");
  head_ += (unsigned long)length;
  head_ += IOTAPS_FLASH_TEXT("\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n");
  headMade_ = true;
}

bool PortalResponse::done() const { return headMade_ && (at_ > count_ || (headOnly_ && at_ > 0)); }

bool PortalResponse::writeTo(Print &out, size_t room) {
  if (!headMade_) makeHead();
  char chunk[128];
  while (room > 0 && !done()) {
    const char *data;
    size_t length;
    bool flash = false;
    if (at_ == 0) {
      data = head_.c_str();
      length = head_.length();
    } else {
      const Piece &piece = pieces_[at_ - 1];
      data = piece.data != nullptr ? piece.data : text_.c_str();
      length = piece.length;
      flash = piece.flash;
    }
    if (offset_ >= length) {
      at_++;
      offset_ = 0;
      continue;
    }
    size_t n = length - offset_;
    if (n > room) n = room;
    if (n > sizeof(chunk)) n = sizeof(chunk);
    const char *from = data + offset_;
    if (flash) {
      memcpy_P(chunk, from, n);
      from = chunk;
    }
    size_t wrote = out.write((const uint8_t *)from, n);
    offset_ += wrote;
    room -= wrote;
    if (wrote < n) break;  // the connection takes no more now
  }
  return done();
}

void portalPage(PortalResponse &response) {
  response.start(200, PortalResponse::Html);
  response.gzip();
  response.addFlash((const char *)PORTAL_PAGE_GZ, sizeof(PORTAL_PAGE_GZ));
}

void portalResult(PortalResponse &response, int status, const char *message) {
  response.start(status, PortalResponse::Html);
  response.addFlash(PORTAL_RESULT_TOP, sizeof(PORTAL_RESULT_TOP) - 1);
  String line;
  portalHtmlEscape(message != nullptr ? message : "", line);
  response.addText(line);
  response.addFlash(PORTAL_RESULT_END, sizeof(PORTAL_RESULT_END) - 1);
}

// -- The connections ---------------------------------------------------------------------------

bool PortalServer::begin(PortalLinks &links, const char *address, const SetupInfo &info) {
  if (slots_ == nullptr) slots_ = new (std::nothrow) Slot[SLOTS];
  if (slots_ == nullptr) return false;
  links_ = &links;
  address_ = address;
  home_ = IOTAPS_FLASH_TEXT("http://");
  home_ += address_;
  home_ += '/';
  portalInfoJson(info, info_);
  asking_ = -1;
  state_ = SetupState::Ready;
  message_ = ssid_ = ip_ = "";
  networks_ = "";
  scanning_ = scanWanted_ = false;
  listedAt_ = millis();
  waitS_ = 0;
  answeredAt_ = millis();
  return true;
}

void PortalServer::end(unsigned long ms) {
  if (slots_ == nullptr) return;
  unsigned long started = millis();
  while (writing() && millis() - started < ms) {
    unsigned long now = millis();
    for (uint8_t i = 0; i < SLOTS; i++) {
      if (slots_[i].phase == Slot::Writing) step(i, now);
    }
    delay(5);
  }
  for (uint8_t i = 0; i < SLOTS; i++) {
    if (slots_[i].phase != Slot::Free) links_->close(i);
  }
  delete[] slots_;
  slots_ = nullptr;
  asking_ = -1;
}

void PortalServer::serve() {
  if (slots_ == nullptr) return;
  unsigned long now = millis();
  for (uint8_t i = 0; i < SLOTS; i++) {
    Slot &slot = slots_[i];
    if (slot.phase == Slot::Free) {
      if (!links_->accept(i)) continue;
      slot.request.reset();
      slot.phase = Slot::Reading;
      slot.since = now;
    }
    step(i, now);
  }
}

bool PortalServer::take(String &ssid, String &password, String &code) {
  if (slots_ == nullptr || asking_ >= 0) return false;  // one network at a time
  for (uint8_t i = 0; i < SLOTS; i++) {
    Slot &slot = slots_[i];
    if (slot.phase != Slot::Parked) continue;
    portalSaveFields(slot.request, ssid, password, code);
    slot.json = slot.request.wantsJson();
    slot.phase = Slot::Waiting;
    asking_ = (int8_t)i;
    askingJson_ = slot.json;
    return true;
  }
  return false;
}

void PortalServer::listed() { listedAt_ = millis(); }

bool PortalServer::wantsScan() {
  bool wanted = scanWanted_;
  scanWanted_ = false;
  return wanted;
}

void PortalServer::answer(const SetupAnswer &answer) {
  state_ = answer.state;
  message_ = answer.message;
  ssid_ = answer.ssid;
  waitS_ = answer.waitS;
  ip_ = answer.ip;
  answeredAt_ = millis();
  if (slots_ == nullptr || asking_ < 0) return;
  bool ended = answer.state != SetupState::Checking && answer.state != SetupState::Connecting;
  if (!askingJson_ && !ended) return;
  // The asking connection may have gone (and its slot be another's now): then the answer stays
  // for /status.json alone.
  if (slots_[asking_].phase == Slot::Waiting) reply((uint8_t)asking_, answer);
  asking_ = -1;
}

void PortalServer::step(uint8_t i, unsigned long now) {
  Slot &slot = slots_[i];
  switch (slot.phase) {
    case Slot::Reading:
      read(i, now);
      break;
    case Slot::Writing:
      if (slot.response.writeTo(links_->out(i), links_->room(i)) || !links_->connected(i) || now - slot.since > RESPONSE_MS) {
        close(i);
      }
      break;
    case Slot::Parked:
    case Slot::Waiting:
      // A phone that left: its network is dropped, or its answer goes nowhere.
      if (!links_->connected(i)) close(i);
      break;
    case Slot::Free:
      break;
  }
}

void PortalServer::read(uint8_t i, unsigned long now) {
  Slot &slot = slots_[i];
  char data[128];
  size_t taken = 0;
  while (slot.request.status() == PortalRequest::Reading && taken < READ_STEP) {
    int ready = links_->available(i);
    if (ready <= 0) break;
    int n = links_->read(i, data, ready < (int)sizeof(data) ? (size_t)ready : sizeof(data));
    if (n <= 0) break;
    slot.request.feed(data, (size_t)n);
    taken += (size_t)n;
  }
  switch (slot.request.status()) {
    case PortalRequest::Reading:
      if (now - slot.since > REQUEST_MS || !links_->connected(i)) close(i);
      break;
    case PortalRequest::Complete:
      route(i);
      break;
    case PortalRequest::Bad:
      slot.response.start(400, PortalResponse::None);
      write(i);
      break;
    case PortalRequest::TooLarge:
      slot.response.start(413, PortalResponse::None);
      write(i);
      break;
  }
}

void PortalServer::route(uint8_t i) {
  Slot &slot = slots_[i];
  PortalResponse &out = slot.response;
  switch (portalRoute(slot.request, address_.c_str())) {
    case PortalRoute::Page:
      portalPage(out);
      break;
    case PortalRoute::Info:
      out.start(200, PortalResponse::Json);
      out.addText(info_);
      break;
    case PortalRoute::Status:
      out.start(200, PortalResponse::Json);
      out.addText(statusJson());
      break;
    case PortalRoute::Scan:
      if (!lists_) {
        out.start(404, PortalResponse::None);
        break;
      }
      // A list that is empty or old asks for a newer one, and the page reads again while it comes.
      if (!scanning_ && (networks_.length() <= 2 || millis() - listedAt_ >= LIST_FRESH_MS)) scanWanted_ = true;
      out.start(scanning_ || scanWanted_ ? 202 : 200, PortalResponse::Json);
      out.addText(networks_.length() > 0 ? networks_ : String("[]"));
      break;
    case PortalRoute::Rescan:
      scanWanted_ = true;
      out.start(202, PortalResponse::None);
      break;
    case PortalRoute::Save:
      slot.phase = Slot::Parked;  // for take()
      return;
    case PortalRoute::Probe:
      out.start(302, PortalResponse::None);
      out.location(home_.c_str());
      break;
    case PortalRoute::BadMethod:
      out.start(405, PortalResponse::None);
      break;
    case PortalRoute::NotFound:
      out.start(404, PortalResponse::None);
      break;
  }
  if (slot.request.method() == PortalRequest::Head) out.headOnly();
  write(i);
}

void PortalServer::reply(uint8_t i, const SetupAnswer &answer) {
  Slot &slot = slots_[i];
  int status = portalAnswerStatus(answer.state);
  if (slot.json) {
    String json;
    portalStatusJson(answer, json);
    slot.response.start(status, PortalResponse::Json);
    slot.response.addText(json);
  } else {
    portalResult(slot.response, status, answer.message);
  }
  write(i);
}

void PortalServer::write(uint8_t i) {
  Slot &slot = slots_[i];
  slot.phase = Slot::Writing;
  slot.since = millis();
  if (slot.response.writeTo(links_->out(i), links_->room(i))) close(i);
}

void PortalServer::close(uint8_t i) {
  links_->close(i);
  slots_[i].phase = Slot::Free;
}

bool PortalServer::writing() const {
  for (uint8_t i = 0; i < SLOTS; i++) {
    if (slots_[i].phase == Slot::Writing) return true;
  }
  return false;
}

// The last answer, a lock's seconds counted down to now.
String PortalServer::statusJson() {
  SetupAnswer last = {state_, message_.c_str(), ssid_.c_str(), 0, ip_.c_str()};
  if (state_ == SetupState::Locked) {
    unsigned long gone = (millis() - answeredAt_) / 1000;
    last.waitS = gone < waitS_ ? waitS_ - gone : 0;
  }
  String json;
  portalStatusJson(last, json);
  return json;
}

}  // namespace iotaps
#endif
