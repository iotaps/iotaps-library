// The setup page's HTTP (1.0.2), apart from the network so the host tests run it: a request read as
// it arrives and never kept whole, its route, the network a phone sends, the answer as the page
// reads it, and a response written in pieces as the connection takes them, the page's text from
// flash. SoftApPortal.h puts it on the hotspot's WiFiServer; only sketches with the hotspot page
// link it.
#pragma once
#include <Arduino.h>

#include "Ports.h"

namespace iotaps {

// One request: the request line, the headers that matter (Host, Content-Length, Accept) and a
// small body, fed a few bytes at a time. Other headers are read past, not kept.
class PortalRequest {
 public:
  static const size_t MAX_REQUEST = 2048;  // the request line, the headers and the body
  static const size_t MAX_BODY = 512;
  static const size_t MAX_LINE = 256;  // the request line; a longer header line is skipped
  enum Status : uint8_t { Reading, Complete, Bad, TooLarge };
  enum Method : uint8_t { Get, Head, Post, Other };
  PortalRequest() { reset(); }
  void reset();
  // Takes the next bytes and says where the request stands; once it is complete (or refused) the
  // rest is ignored.
  Status feed(const char *data, size_t length);
  Status status() const { return status_; }
  Method method() const { return method_; }
  const char *path() const { return path_; }  // without the query: "/status.json"
  const char *host() const { return host_; }  // as sent ("192.168.4.1:80"); "" when none was
  bool wantsJson() const { return wantsJson_; }  // Accept names application/json (the page's script)
  const char *body() const { return body_; }
  size_t bodyLength() const { return bodyLength_; }

 private:
  void takeLine();
  void takeRequestLine();
  Status status_;
  Method method_;
  bool sawRequestLine_, inBody_, lineTooLong_, wantsJson_;
  size_t total_, lineLength_, bodyLength_, contentLength_;
  char line_[MAX_LINE];
  char path_[96];  // a longer path is cut, so it is none of the page's
  char host_[64];
  char body_[MAX_BODY + 1];
};

// Where a request goes. Probe: a request for another host (a phone's captive-portal check, an
// app, once the hotspot's DNS answers every name with the board) or a known check's path: sent
// to the page. BadMethod: a page path with the wrong method.
enum class PortalRoute : uint8_t { Page, Info, Scan, Status, Save, Rescan, Probe, NotFound, BadMethod };
// `ours`: the hotspot's address ("192.168.4.1").
PortalRoute portalRoute(const PortalRequest &request, const char *ours);

// The network a phone sends (POST /save): a form, ssid=..&password=..&code=.. (the page's script
// sends the same and asks for a JSON reply).
void portalSaveFields(const PortalRequest &request, String &ssid, String &password, String &code);
// One field of a form body ("" when it is missing), +, %XX and UTF-8 decoded; a % without two hex
// digits stays as it is.
String portalFormValue(const char *body, size_t length, const char *name);

// The answer as the page reads it, from /status.json and as a JSON save's reply:
// {"state","message"[,"ssid"][,"wait_s"][,"ip"]}.
void portalStatusJson(const SetupAnswer &answer, String &out);
// The board as the page's header shows it (/info.json):
// {"device","name","chip","firmware","sdk","hotspot"}.
void portalInfoJson(const SetupInfo &info, String &out);
// Text for an HTML page: & < > " ' as entities.
void portalHtmlEscape(const char *text, String &out);
// Text as a JSON string, quoted: " \ and control characters escaped, the bytes of UTF-8 as they
// are (a network's name may be any bytes).
void portalJsonString(String &out, const char *text);

// A response: its status line and headers, then up to three pieces of body (text in flash, or
// text the portal made), written as the connection takes them.
class PortalResponse {
 public:
  enum Type : uint8_t { None, Html, Json, Text };
  void start(int status, Type type);
  void location(const char *url);  // a redirect's target
  void gzip() { gzip_ = true; }   // the body is gzip-compressed
  void addFlash(const char *data, size_t length);
  void addText(const String &text);  // at most one piece of text, kept here
  void headOnly() { headOnly_ = true; }  // HEAD: the headers alone
  // Writes at most `room` bytes of what is left to `out`, fewer when it takes fewer; true once
  // the whole response has gone.
  bool writeTo(Print &out, size_t room);
  bool done() const;
  int status() const { return status_; }

 private:
  struct Piece {
    const char *data;  // nullptr: text_
    size_t length;
    bool flash;
  };
  void makeHead();
  int status_ = 0;
  Type type_ = None;
  String location_, text_, head_;
  Piece pieces_[3];
  uint8_t count_ = 0, at_ = 0;  // at_: 0 the head, then the pieces from 1
  size_t offset_ = 0;
  bool headOnly_ = false, headMade_ = false, gzip_ = false;
};

// The setup page (PortalPage.h: gzip-compressed, from tools/portal).
void portalPage(PortalResponse &response);
// What a form sent without script gets back: a small page with the outcome and a way back.
void portalResult(PortalResponse &response, int status, const char *message);
// The reply to a page that sent a network: the outcome's page (a form), or the answer's JSON
// (from the page's script); 202 while the board is joining, 200 once saved, 429 locked, 400 the
// other refusals.
int portalAnswerStatus(SetupState state);

// The hotspot's DNS (1.0.2): a phone that joins asks for its captive-portal check's name, and the
// answer to every name is the board, so the phone opens the page by itself. Rewrites the query in
// `packet` (`length` bytes of a buffer of `capacity`) into the answer: for A (and ANY) questions
// `ip`, for any other type none (the name exists, with no such record). Returns the answer's
// length, 0 for a packet that is not one standard query (nothing is sent back).
size_t portalDnsAnswer(uint8_t *packet, size_t length, size_t capacity, const uint8_t ip[4]);
const size_t PORTAL_DNS_MAX = 512;  // the largest query read: UDP DNS without EDNS
const unsigned long PORTAL_DNS_TTL_S = 60;

// The hotspot's connections as PortalServer uses them, by slot: SoftApPortal.h gives the WiFi
// ones, the host tests their own.
class PortalLinks {
 public:
  virtual ~PortalLinks() {}
  virtual bool accept(uint8_t slot) = 0;  // a waiting connection into the slot; false: none
  virtual int available(uint8_t slot) = 0;
  virtual int read(uint8_t slot, char *data, size_t size) = 0;
  virtual size_t room(uint8_t slot) = 0;  // what the connection takes now without waiting
  virtual Print &out(uint8_t slot) = 0;
  virtual bool connected(uint8_t slot) = 0;
  virtual void close(uint8_t slot) = 0;
};

// Up to SLOTS connections to the setup page at a time (more wait to be accepted): each request
// read as it arrives, routed and answered as its connection takes it, so no phone holds up
// another or the board. A network sent waits until the board takes it (take()); the board's
// answers go back to that connection and to /status.json for everyone.
class PortalServer {
 public:
  static const uint8_t SLOTS = 3;
  static const unsigned long REQUEST_MS = 2000;    // a request has this long to arrive
  static const unsigned long RESPONSE_MS = 10000;  // a response this long to leave
  static const size_t READ_STEP = 512;            // read at most this much of a request a step
  // Takes the connections' memory (about 1 KB each) until end(); false without it. `address`:
  // the hotspot's ("192.168.4.1"); `info`: the board, for /info.json.
  bool begin(PortalLinks &links, const char *address, const SetupInfo &info);
  // The responses on their way get up to `ms` to leave; then every connection closes.
  void end(unsigned long ms);
  bool on() const { return slots_ != nullptr; }
  void serve();
  // The next network sent, once the last one's answer is over; false: none.
  bool take(String &ssid, String &password, String &code);
  // A network from the page's script hears the first answer at once (Connecting, or why not) and
  // then reads /status.json; a form without script waits for the outcome and gets the page with it.
  void answer(const SetupAnswer &answer);
  // The networks nearby (/scan.json): the board fills networks() and says listed() (the list
  // stays until a newer one replaces it), and scanning(true) while a newer one is on its way:
  // /scan.json answers 202 then, with the list it has. POST /rescan asks for a scan, and so does a
  // page that reads a list that is empty or older than LIST_FRESH_MS: wantsScan() says so, once.
  // listsNetworks(false): a board that does not scan, /scan.json is 404 (the page shows no list).
  static const unsigned long LIST_FRESH_MS = 60000;
  String &networks() { return networks_; }
  void listed();
  void scanning(bool on) { scanning_ = on; }
  bool wantsScan();
  void listsNetworks(bool on) { lists_ = on; }

 private:
  struct Slot {
    // Parked: a network that waits for take(). Waiting: one the board is answering.
    enum Phase : uint8_t { Free, Reading, Parked, Waiting, Writing };
    PortalRequest request;
    PortalResponse response;
    Phase phase = Free;
    unsigned long since = 0;  // when the request or the response began
    bool json = false;        // the page's script sent it: the reply is JSON
  };
  void step(uint8_t i, unsigned long now);
  void read(uint8_t i, unsigned long now);
  void route(uint8_t i);
  void reply(uint8_t i, const SetupAnswer &answer);
  void write(uint8_t i);
  void close(uint8_t i);
  bool writing() const;
  String statusJson();

  PortalLinks *links_ = nullptr;
  Slot *slots_ = nullptr;
  String address_, home_;  // "192.168.4.1" and "http://192.168.4.1/"
  String info_;            // /info.json
  String networks_;        // /scan.json
  bool scanning_ = false, scanWanted_ = false, lists_ = true;
  unsigned long listedAt_ = 0;
  int8_t asking_ = -1;      // the slot whose network the board is answering
  bool askingJson_ = false;
  SetupState state_ = SetupState::Ready;  // the last answer, for /status.json and the page
  String message_, ssid_, ip_;
  unsigned long waitS_ = 0, answeredAt_ = 0;
};

}  // namespace iotaps
