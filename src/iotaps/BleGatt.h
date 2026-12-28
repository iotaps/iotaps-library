// The Bluetooth setup service's values (1.0.2, protocol 1), apart from the stack so the host tests
// run them: what the board says about itself, its answers, the networks nearby and the commands it
// takes. platform/BlePortal.h puts them in its characteristics (the UUIDs are also in
// web/src/lib/ble-setup.ts).
#pragma once
#include <Arduino.h>

#include "Ports.h"

namespace iotaps {

const uint8_t BLE_PROTO = 1;
const size_t BLE_VALUE_MAX = 512;  // one characteristic's value, read whole with a long read
const size_t BLE_NOTE_MAX = 20;    // what a notification carries at the smallest MTU (23)

// info: {"proto":1,"device","name","chip","fw","sdk","features":["rescan"[,"identify"]],
// "security":[0[,1]]}. `identify`: the board has a status LED to blink. `sealed`: it takes
// requests sealed in a session (security 1, BleSession.h); 0 is a plain request, which consoles
// of 1.0.1 send. Within BLE_VALUE_MAX: a name or firmware too long for it is left out.
void bleInfoJson(const SetupInfo &info, bool identify, bool sealed, String &out);
// status: {"state","detail","message"[,"ssid"][,"wait_s"][,"ip"]}. "state" is the word of 1.0.1
// (ready, checking, saved, refused), so consoles of then still read it; "detail" the 1.0.2 one.
// Within `limit` bytes: past it (a network name of escapes) without the message and the name,
// which the console then words itself from the detail.
void bleStatusJson(const SetupAnswer &answer, String &out, size_t limit = BLE_VALUE_MAX);
// What a status notification carries when the connection's MTU leaves no room for the value:
// {"state"} in at most BLE_NOTE_MAX bytes. A console of 1.0.2 reads the value after any
// notification; one of 1.0.1 at least hears the outcome.
void bleStatusNote(SetupState state, String &out);
// scan: {"scanning":true|false,"networks":[...]}, `networks` as scanListJson writes it ("" none
// yet). Its notification is {"scanning":...} alone; the console then reads the value.
void bleScanJson(bool scanning, const String &networks, String &out);
void bleScanNote(bool scanning, String &out);
// A command written to the command characteristic: "rescan" or "identify" (spaces and line ends
// around it ignored); anything else is None.
enum class BleCommand : uint8_t { None, Rescan, Identify };
BleCommand bleCommandOf(const uint8_t *data, size_t length);

}  // namespace iotaps
