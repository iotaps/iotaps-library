# IoTAPS Library

[![Version](https://img.shields.io/badge/version-1.0.2-0a6b63.svg)](CHANGELOG.md)
[![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-ESP32%20%7C%20ESP8266%20%7C%20RP2040%20%7C%20Arduino%20%7C%20Linux-444.svg)](#supported-hardware)

The official C++ / Arduino device SDK for **[IoTAPS](https://iotaps.com)** — built for reliable industrial, commercial, and production IoT fleets.

Connect ESP32, ESP8266, Raspberry Pi Pico W / Pico 2 W, Arduino Wi-Fi, Ethernet, Cellular (GSM/LTE), Linux / Raspberry Pi, and AVR gateway boards to IoTAPS over **always-verified MQTT/TLS (port 8883)**. There is no plaintext fallback; resource-constrained AVR boards connect through a secure serial gateway instead.

- **Website & Cloud Console:** [https://iotaps.com](https://iotaps.com)
- **Support:** [support@iotaps.com](mailto:support@iotaps.com)
- **Security Disclosures:** [security@iotaps.com](mailto:security@iotaps.com)

---

## Key Capabilities

- **Verified MQTT over TLS:** Mandatory server certificate chain and hostname verification on port 8883 with built-in Let's Encrypt root/intermediate trust anchors (and private CA support via the console download).
- **Non-Blocking Fleet Architecture:** Background network task on RTOS boards (ESP32, Mbed OS, Pico W FreeRTOS, Linux) and strictly bounded waits everywhere else — losing network connectivity never stalls `loop()`, timers, or control logic.
- **Datastreams & Real-Time Control:** Send telemetry with `virtualWrite()` / `beginGroup()`, handle dashboard commands with `IOTAPS_WRITE(V1)` / `IOTAPS_WRITE_DEFAULT()`, and restore device state with `syncAll()`.
- **Multi-Network Failover:** Combine up to 4 network interfaces (e.g., Wi-Fi → Ethernet → LTE) with automatic failover and periodic failback.
- **Offline Continuity:** Flash-backed offline telemetry buffering (NVS on ESP32, LittleFS on ESP8266 & Pico W) with timestamped backfill (`measured_at`) plus automatic command state restoration across power cuts.
- **Zero-Code Field Provisioning:** Wi-Fi AP Hotspot (`<IoTAPSWifiSetup.h>`), Bluetooth LE (`<IoTAPSBleSetup.h>`), USB Web Serial setup, and automatic Wi-Fi recovery.
- **Cryptographically Signed OTA Updates:** Ed25519 signature verification, SHA-256 integrity check, template-match enforcement, and rollback protection where supported by hardware.
- **Operational Observability:** Structured remote logging (`error`, `warn`, `info`, `debug`), device health metrics, events, dynamic widget properties, device metadata, timezone-aware local time, secret rotation without reflashing, status LED & button presets, and an interactive serial diagnostics console.

---

## Installation

### Arduino IDE (Library Manager)

1. Open **Sketch → Include Library → Manage Libraries...**
2. Search for **IoTAPS** and install **IoTAPS** (`v1.0.2`).
3. When prompted, accept the dependencies: **MQTT** (by Joel Gaehwiler, `>= 2.5.2`) and **ArduinoJson** (by Benoit Blanchon, `^7.2.1`).

### PlatformIO

Add IoTAPS from the PlatformIO registry, by its name rather than a zip URL, with its dependencies:

```ini
lib_deps =
  iotaps/IoTAPS @ ^1.0.2
  256dpi/MQTT @ ^2.5.2
  bblanchon/ArduinoJson @ ^7.2.1
```

On the classic ESP32 and the ESP32-S3 add `board_build.partitions = min_spiffs.csv` (see the partition note below).

### IoTAPS Cloud Console ZIP (Private CA / Signed OTA Keys)

You can also download the pre-configured ZIP from **IoTAPS Cloud → Library** (which embeds your deployment's broker host, root certificates, and Ed25519 OTA signing keys in `src/iotaps/Defaults.h`) and install it via **Sketch → Include Library → Add .ZIP Library...**. Use it for a private deployment, or where a board should check updates before downloading them and take trust updates; otherwise install from Library Manager or the PlatformIO registry. The console serves only the current version.

---

## Quick Start

Copy the four `#define` lines from your device's **Connect** tab in IoTAPS Cloud and place them above `#include <IoTAPS.h>`:

```cpp
#define IOTAPS_FIRMWARE      "my-device 1.0.0"
#define IOTAPS_TEMPLATE_ID   "tpl_7k2m9qx4hp"
#define IOTAPS_DEVICE_ID     "dev_7k2m9qx4hp"
#define IOTAPS_DEVICE_SECRET "paste-your-device-key"
#include <IoTAPS.h>

#define WIFI_SSID     "your-wifi"
#define WIFI_PASSWORD "your-wifi-password"
#define RELAY_PIN     5

IOTAPS_WRITE(V10) {
  int state = param.asInt() ? HIGH : LOW;
  digitalWrite(RELAY_PIN, state);
  IoTAPS.virtualWrite(V10, state);  // Confirm applied state to the dashboard
}

void setup() {
  Serial.begin(115200);
  pinMode(RELAY_PIN, OUTPUT);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD);
}

void loop() {
  IoTAPS.run();
  IOTAPS_EVERY_N_MINUTES(1) {
    IoTAPS.virtualWrite(V1, analogRead(A0));
  }
}
```

### Alternative Credential & Configuration Styles

- **External Config Header (`ConfigHeader` example):** Download `iotaps_config.h` from your device's **Connect** tab and place it beside your sketch so secrets remain out of version control.
- **Zero-Code Wi-Fi Provisioning:** Omit Wi-Fi credentials with `IoTAPS.begin()` and include `<IoTAPSWifiSetup.h>` (AP Hotspot) or `<IoTAPSBleSetup.h>` (Bluetooth LE).
- **Custom Broker / Explicit Credentials:** Populate `IoTAPSConfig` (`host`, `port`, `deviceId`, `secret`, `rootCa`, or explicit `clientId` / `username` / `password` / `topic`) and call `IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD, config)` or `IoTAPS.begin(network, config)`.
- **Compile-Time Macros (above `#include <IoTAPS.h>`):**
  - `#define IOTAPS_DEFAULT_HOST "mqtt.example.com"` / `IOTAPS_DEFAULT_PORT` / `IOTAPS_DEFAULT_ROOT_CA` — override the built-in broker host, TLS port, or root CA PEM.
  - `#define IOTAPS_PRINT Serial1` — redirect library output (default `Serial`).
  - `#define IOTAPS_DEBUG` — print MQTT protocol traffic (secrets are always redacted).
  - `#define IOTAPS_NO_LOGO` — omit startup banner from flash.
  - `#define IOTAPS_NO_CONSOLE` — omit built-in serial console commands.
  - `#define IOTAPS_BOARD_<NAME>` / `IOTAPS_STATUS_LED` / `IOTAPS_SETUP_BUTTON` — override board LED/button pins (`-1` disables).

---

## Supported Hardware

| Board Family | Network Adapter | TLS Engine | USB Setup | OTA Updates |
|---|---|---|---|---|
| **ESP32, ESP32-S2, ESP32-S3, ESP32-C3, ESP32-C6** | Built-in Wi-Fi | mbedTLS (core) | Yes | Built-in |
| **ESP32 Ethernet** (WT32-ETH01, Olimex POE, LAN8720, W5500) | `<IoTAPSEsp32Ethernet.h>` | mbedTLS (core) | Yes | Built-in |
| **ESP8266 / NodeMCU** | Built-in Wi-Fi | BearSSL (core) | Yes | Built-in |
| **Raspberry Pi Pico W / Pico 2 W** | Built-in Wi-Fi | BearSSL (core) | Yes (FS layout) | Built-in (FS layout) |
| **Arduino MKR WiFi 1010, Nano 33 IoT** | WiFiNINA | SSLClient | No | Opt-in (`<IoTAPSSamdOta.h>`) |
| **Arduino Nano RP2040 Connect** | WiFiNINA | SSLClient | No | Opt-in (`<IoTAPSNanoRp2040Ota.h>`) |
| **Arduino UNO R4 WiFi** | WiFiS3 | Module TLS | No | Opt-in (`<IoTAPSUnoR4Ota.h>`) |
| **Arduino Portenta H7, GIGA R1 WiFi, Opta** | Mbed Wi-Fi / `<IoTAPSMbedEthernet.h>` | Mbed TLS | No | Opt-in (`<IoTAPSMcuboot.h>`) |
| **Arduino Nicla Vision** | Mbed Wi-Fi | Mbed TLS | No | USB upload |
| **W5100 / W5500 Ethernet** (32 KB+ RAM boards) | `<IoTAPSEthernet.h>` | SSLClient | Board-dependent | Board-dependent |
| **Cellular Modems** (SIM7600, A7670, SIM7000, BG96, SIM800) | `<IoTAPSCellular.h>` (TinyGSM) | Modem TLS or SSLClient | Board-dependent | Board-dependent |
| **Custom TLS Transport** | `<IoTAPSClient.h>` | User TLS `Client` | Board-dependent | Board-dependent |
| **Linux / Raspberry Pi** | System networking | OpenSSL | No | System package manager |
| **Arduino Uno, Nano, Mega (AVR)** | Serial link (`<IoTAPSLink.h>`) via gateway | On gateway | No | USB upload |

> **Partition Scheme Note (every ESP32 family board but the ESP32-S2):**
> Select **Tools → Partition Scheme → Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)** in Arduino IDE, or add `board_build.partitions = min_spiffs.csv` in `platformio.ini`. From 1.0.2 the classic ESP32 and the ESP32-S3 need it too: the library takes nearly all of their default 1.2 MB app slot (`Basic`: 97 %), which leaves too little room for a sketch's own code and for updates over the air. The IoTAPS console builds so already. Boards whose Arduino IDE entry has no partition menu (DOIT DevKit V1, NodeMCU-32S) build as **ESP32 Dev Module**. Classic 4 MB ESP32 boards using `<IoTAPSBleSetup.h>` require **Huge APP (3MB No OTA)** or an 8 MB flash module to retain OTA. A board already in use keeps the partition table it was flashed with: an update over the air cannot change it, so move it over USB.

### Board Health Telemetry

Every connected board reports uptime, signal strength (RSSI), chip identifier, `fw_features`, and connectivity counters (`reconnects`, `net_switches`, `offline_s`), plus hardware-specific metrics where supported:

| Board Family | CPU & Load | Heap Metrics | Chip Temp | Reset Reason | Flash Size | Boot Count |
|---|---|---|---|---|---|---|
| **ESP32 family** | `cpu_mhz` (+ `cpu_load_pct` on ESP32) | free, min free, max block | S2, S3, C3, C6 | Yes | Yes | Yes |
| **ESP8266** | `cpu_mhz` | free, max block | — | Yes | Yes | Yes |
| **Pico W / Pico 2 W** | `cpu_mhz` | free | Yes | Yes | Yes | Yes |
| **MKR WiFi 1010, Nano 33 IoT** | `cpu_mhz` | free | — | Yes | Yes | — |
| **UNO R4 WiFi** | `cpu_mhz` | free | — | — | Yes | — |
| **Portenta, GIGA, Nicla, Opta, Nano RP2040** | `cpu_mhz` | Mbed heap stats | — | Yes | Yes | — |

---

## TLS Trust & Root Certificates

IoTAPS's broker has a Let's Encrypt certificate, signed by one of the YR1, YR2 or YR3 intermediates (RSA 2048, valid until 2028-09-02), which Root YR signs (cross-signed by ISRG Root X1). The library ships ISRG Root X1 and X2, and every board checks the chain and the host name before it sends anything.

| Board | Trusts the broker with | `tls_trust` | `tls_trust_expires` |
|---|---|---|---|
| **ESP32 family** (default) | The YR intermediates the library swaps in for the Let's Encrypt roots | `le-yr` | `2028-09-02` |
| **ESP32 family** with `config.tlsTrust = IOTAPS_TRUST_ROOTS` | ISRG Root X1 and X2 as given (`rootCa`, or the console's USB setup); the board also checks the YR intermediate's and Root YR's signatures (4096-bit keys) | `isrg-x1x2` | `2035-06-04` |
| **ESP8266, Pico W and the other boards** | The roots as given (ISRG Root X1 and X2 by default) | `isrg-x1x2` | `2035-06-04` |
| **Any board with a private CA** (the console's ZIP of a private deployment) | That CA | `custom` | — |
| **ESP32 family** built from the console's ZIP, after a trust update | The trust bundle IoTAPS sent | `bundle` | The bundle's last day |

**Trust updates (ESP32 family).** A board built from the IoTAPS Cloud console's ZIP (which carries the platform's signing keys) takes a trust bundle from IoTAPS: new roots for the broker's certificate, retained for every board on `v1/trust` and signed with the platform's update keys. The board checks the signature and the SHA-256, keeps the bundle in NVS (up to 6 KB, only while NVS keeps a page and 2 KB more free) and uses it from its next connection, before its own roots. Three certificate failures in a row with the trust in use switch to the other one, so a bundle cannot keep a board away. It then reports `tls_trust` `bundle`, the bundle's last day as `tls_trust_expires`, its version as `tls_trust_bundle`, and `trust-update` in `fw_features`. Builds without the platform's keys (Library Manager) and other boards take none.

The board says which on Serial when it starts (`TLS trust: …`) and reports it as the `tls_trust` and `tls_trust_expires` attributes. A board with several networks (an ESP32's Wi-Fi with a modem, say) reports the trust that ends first among them. With `IOTAPS_TRUST_ROOTS` and roots that do not include the ISRG roots, the ESP32 does what `IOTAPS_TRUST_AUTO` does and warns on Serial.

### Root certificates on Wi-Fi modules

The library refuses to connect when the network cannot verify the broker with the connection's root certificate. The UNO R4 WiFi, Mbed boards and LTE modems take the certificate from the sketch; nothing has to be uploaded. On WiFiNINA boards TLS runs on the board (SSLClient), so the NINA module's own certificate list does not matter.

---

## Multi-Network Failover

Register up to 4 network transports in priority order (`src/iotaps/MultiNetwork.h`):

```cpp
#include <IoTAPS.h>
#include <IoTAPSEsp32Ethernet.h>

IoTAPSEsp32Ethernet ethernet;

void setup() {
  ETH.begin();
  IoTAPS.addNetwork(IoTAPS.wifi()).addNetwork(ethernet);
  IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD);
}
```

- Fails over to the next interface after `config.failoverMs` (default `60 s`) without IP or cloud connectivity.
- Periodically probes higher-priority networks every `config.failbackMs` (default `5 min`) and returns automatically once restored.
- Reports active `net_type` and cumulative `net_switches` telemetry.

### Several Wi-Fi networks
A board keeps up to 5 networks that Wi-Fi setup sent it (the hotspot page, Bluetooth, the Connect tab over USB), the newest first, and moves between them without setup. A sketch may name more of its own beside `begin()`'s, at most 4:
```cpp
IoTAPS.addWifi("Office", "office-password").addWifi("Phone", "hotspot-password");
IoTAPS.begin(WIFI_SSID, WIFI_PASSWORD);
```
- With one network the board joins it as before. With several, after a restart it first tries the one it last reached IoTAPS over; when that fails, or after a drop the Wi-Fi did not heal within 20 s, it scans and tries those in reach, the saved ones before the sketch's and the strongest first, then the rest (a hidden network shows in no scan). Each network gets up to 20 s, less when the Wi-Fi says the password is wrong or the network is not there. On boards without scans (UNO R4 WiFi, MKR WiFi 1010, Nano 33 IoT, Pico W on arduino-pico before 6) they are tried in that order.
- A network over which IoTAPS stays out of reach for 5 minutes (no internet behind the router, a sign-in page) goes after the others until another one also fails.
- The network over which the board reached IoTAPS goes first among the saved ones, for the next start. A saved network of the same name as one in the sketch replaces it (a changed password). Flashing a sketch with different Wi-Fi starts the saved list over.
- The serial console's `wifi` command names the network in use and the others; `forget-wifi` and the setup button forget every saved network and set the sketch's own aside until other Wi-Fi is flashed, so setup opens.
- **From the Connect tab:** a member who may change the device's connection adds a network, keeps one alone, or forgets one, while the board is online (`fw_features` `wifi-remote`: the ESP32 from Arduino-ESP32 4, the ESP8266 and the Pico W, on a device-ID login). The password is sealed in the browser with the device's setup key, so IoTAPS never reads it (`src/iotaps/WifiChange.h`, topic `v1/d/<device ID>/wifi`). The board tries the network first and goes back to the one it had when IoTAPS cannot be reached over it within 90 s (sooner when the Wi-Fi says the password is wrong or the network is not there); IoTAPS shows the board in Wi-Fi setup meanwhile, so offline alerts wait, and the Connect tab says how it went. The network in use cannot be forgotten.
- Not with `addNetwork()`: there the first network is the Wi-Fi one.
- The saved list keeps the first network where 1.0.1 kept its one, so a board whose update rolls back to 1.0.1 still joins it.

---

## Non-Blocking Execution & Offline Continuity

| Platform | Network Execution | Worst-Case `loop()` Pause Offline |
|---|---|---|
| **ESP32 family** | Dedicated FreeRTOS task (Core 0) | None |
| **Mbed OS** (Portenta, GIGA, Nicla, Opta) | Dedicated Mbed OS thread | None |
| **Pico W / 2 W (FreeRTOS SMP)** | Dedicated FreeRTOS task | None |
| **Linux / Raspberry Pi** | Dedicated POSIX thread | None |
| **Single-threaded MCUs** (ESP8266, SAMD, UNO R4, Pico W bare-metal) | Inside `IoTAPS.run()` with bounded waits | Bounded by `tcpTimeoutMs` (5 s) per backoff window |
| **AVR Link Boards** | Offloaded to gateway | None |

Set `config.backgroundNetwork = false` if your firmware already manages its own dedicated RTOS networking task.

Where the network runs inside `IoTAPS.run()` (ESP8266 and the other single-threaded boards), wait with `IoTAPS.delay(ms)` instead of `delay(ms)`: it waits the same, and keeps pings, the heartbeat and queued values going so the broker does not drop the board. Command handlers wait for the next `IoTAPS.run()`. With a network task it is a plain `delay()`. A `loop()` that leaves more than the MQTT keepalive between two `IoTAPS.run()` calls is reported once on Serial.

- **Offline Telemetry Buffering:** Readings taken while offline are stored in flash (up to 8 KB in NVS on ESP32; up to 64 KB in LittleFS on ESP8266 & Pico W) and uploaded oldest-first with `measured_at` timestamps upon reconnection. Oldest segments rotate automatically when full (`config.offlineStoreKb = 0` disables).
- **Power-Loss Command Restore:** Latest command values per key are persisted in flash (`restoreCommands`) and replayed to `IOTAPS_WRITE` handlers at boot before network connectivity is established.
- **No Unintended Restarts:** Transient Wi-Fi or broker outages never reboot the MCU (`offlineRestartMs = 0` and `networkStuckMs = 0` by default).
- **Planned Gaps Are Not Outages:** Every clean "offline" says why the board leaves (`reason`: `restart`, `update`, `setup` or `console`). IoTAPS shows the device as Restarting, Updating, In Wi-Fi setup or Set up over USB for that gap (2, 10, 10 and 5 minutes) instead of Offline. Offline alerts wait until the gap ends and then count from its end. The MQTT last will never carries a reason: a lost connection is still an outage.
- **Spread-Out Reconnects:** After a lost link the board waits a random 0–5 s before its first retry, then backs off from 1 s to 30 s, each wait between half and all of the backoff, so boards that lost IoTAPS together (a broker restart) do not all come back at the same moment.
- **Restart Diagnostics:** After any restart the board reports why (`reset_reason`), what the library was doing (`last_reset_step`: `wifi`, `connect`, `online`, `publish`, `ota`, `setup`, `sketch`…), after how long (`last_reset_uptime_s`), the free memory (`last_reset_heap`) and whether the library asked for it (`last_reset_planned`: `no`, `update`, `restart`, `tls_memory`…). They come from a 32-byte breadcrumb that a reset leaves in place and a power cut clears: RTC memory on ESP32, the last 8 blocks of the RTC user memory on ESP8266, uninitialised RAM on Pico W (arduino-pico 6 or later). Watchdog, crash and brownout restarts are counted (`resets_watchdog`, `resets_panic`, `resets_brownout`), and so are watchdog or crash restarts in a row that each came within 2 minutes of starting (`crash_loop`, back to 0 once the board has run 2 minutes; 3 is a crash loop). The device page shows the last restart, and a platform alert rule can watch for "Device restarted unexpectedly".
- **Watchdog:** The network task is under the chip's watchdog (`watchdogSeconds`, 60 s by default; ESP32's task watchdog, which the library sets to restart the board after that long for every task it watches; Pico W with FreeRTOS from arduino-pico 6): a network task that hangs restarts the board, and the restart is reported with its step. The library's own waits stay far below it. Where the network runs inside `IoTAPS.run()` nothing is watched unless `config.watchLoop = true` (then wait with `IoTAPS.delay()`); the ESP8266's own watchdogs apply as before. With `networkStuckMs` set, a network task stuck for twice that long restarts the board too. `iotapsRestartAllowed()` lets a sketch say "not now" to the library's own restarts.
- **Low Memory:** When the free memory or the largest free block stays below the chip's floor for 10 minutes (ESP32 16 KB / 8 KB, ESP8266 6 KB / 3 KB, Pico W 16 KB free), the board says "offline" and restarts cleanly before it hangs (planned reason `low_memory`). It waits while an update or Wi-Fi setup is under way, and while `iotapsRestartAllowed()` says not now. This happens only after the memory was above the floor earlier in the same run: memory that is low from the start is only reported on Serial, as a restart would not help. `config.lowMemoryRestart = false` only reports.
- **Weak Power Supplies:** On the ESP32, two brownout restarts in a row, each within 2 minutes of starting, lower the Wi-Fi's transmit power one step (17, 15, 13, then 11 dBm). The step is kept in flash and reported as `wifi_tx_power`, and the device page says to check the power supply.
- **Fast Wi-Fi Recovery:** When the Wi-Fi link has been down for 3 s the MQTT session is closed at once, so the board reconnects as soon as the Wi-Fi is back instead of after the link watchdog (about 90 s). After a drop the ESP driver's own reconnect gets 15 s before the library joins again. Why the Wi-Fi last went down is reported as the `wifi_disconnect_reason` attribute (`beacon_timeout (200)`, `no_ap_found (201)`, `4way_handshake_timeout (15)`…) and shown on the device page.

---

## Wi-Fi Provisioning & Recovery

| Board Family | Header | Provisioning Experience |
|---|---|---|
| **ESP32-S3, ESP32-C3, ESP32-C6** | `<IoTAPSBleSetup.h>` | Bluetooth LE provisioning from the IoTAPS Cloud Connect tab (Chrome / Android / Desktop); continues retrying saved Wi-Fi concurrently and closes BLE automatically on reconnect. The card lists the networks with their signal, security and channel as the setup page does, rescans, and **Identify** flashes the board's status LED white for 10 s. Bluetooth opens again each time setup does, without a restart. |
| **ESP32, ESP32-S2, ESP8266, Pico W / 2 W** | `<IoTAPSWifiSetup.h>` | Opens the WPA2 hotspot `IoTAPS-<device ID>`; its 8-character password is on the device's **Connect** tab and the Serial monitor. Joining it opens the setup page by itself (`http://192.168.4.1`), which asks for the 6-digit setup code. The hotspot runs beside the station: the board keeps trying its own Wi-Fi while no phone is on the hotspot and closes setup as soon as the Wi-Fi is back (Pico W from arduino-pico 6; older Pico cores alternate 10 min hotspot / 5 min Wi-Fi retry). A board that reached IoTAPS since it started opens at most two windows in a row (`configSkipLimit`). |
| **All USB-capable boards** | Built-in | USB Web Serial setup from the device's **Connect** tab. |

On the classic ESP32, Bluetooth runs on Bluedroid, which needs far more memory than NimBLE on the S3, C3 and C6. While Bluetooth runs, the library lends it the 48 KB it keeps for TLS handshakes (none happens during setup) and takes it back after. If the board still restarts while Bluetooth starts, Bluetooth setup stays off for that firmware: the hotspot and USB still set the board up, Serial says how much memory there was, and the next firmware tries Bluetooth again.

The 6-digit setup code is derived from the device's secret, the same way the console computes it (`src/iotaps/SetupCode.h`), so the code on the device's **Connect** tab and on the Serial monitor always agree. While IoTAPS rotates the secret the board takes the code of either secret, so a new code shown on the Connect tab already works. Codes are compared in constant time.

The page at `http://192.168.4.1` names the board (device ID, chip, firmware) and lists the networks nearby, strongest first and each name once, with signal bars, a lock on those that take a password, the channel, and **Saved** on the network the board keeps. **Rescan** looks again (a scan takes the board a few seconds), and a list over a minute old is refreshed when a phone opens the page. On the ESP32, enterprise networks (an 802.1X sign-in with a user name) are listed but cannot be picked, because the board cannot sign in to them. **Other network…** takes a name typed in, such as a hidden network's. Older Pico cores, whose hotspot has the radio to itself, show no list: the name is typed. After **Connect** the page shows each step: joining the network, reaching IoTAPS, online with the board's new address. The hotspot stays up to 30 s after the board joined, so the page can say it is online. Up to three phones or tabs can use it at once, and its form also works without JavaScript. The page is about 6 KB in flash (gzip), built into `src/iotaps/PortalPage.h`.

A network sent from the page or over Bluetooth is tried before it is kept: with the right setup code the board joins it while setup stays open (for up to 20 s) and saves it only once it is on it. Otherwise the page or the Connect tab says why (**wrong password**, **network not found**, or no answer in time), nothing is saved and the board goes back to the Wi-Fi it had. Wrong setup codes are slowed down: after 5 in a row no code is checked for 30 s, then twice as long after each next 5 (at most 15 minutes), counted together for the hotspot and Bluetooth; closing setup starts the count over. (Older Pico cores, whose hotspot has the radio to itself, still save the network untried.)

Over Bluetooth the network's name, its password and the setup code travel encrypted (library 1.0.2 and the current IoTAPS console). The board and the Connect tab agree on a key for that one connection (X25519), bound to the device's setup key, which only the board and the people IoTAPS shows the setup code to have: the console fetches it with a fresh second factor where the platform asks for one, and the audit log records `credential.setup_key_used`. The request and every answer about it are sealed with AES-128-GCM and numbered: the password, the setup code and the network sent cannot be read off the air, and a recorded exchange cannot be played back. (The list of networks nearby stays readable, as the networks broadcast their names anyway.) The console needs Chrome or Edge 133 or later for it. The board still takes the unencrypted request of older consoles. A board whose secret is no longer the one IoTAPS has (regenerated since it was flashed) cannot decrypt the Wi-Fi; flash it again or send the Wi-Fi over USB. The protocol is in `src/iotaps/BleSession.h`, and shared test vectors keep the board and the console to it.

If Wi-Fi drops for `setupAfterMs` (default `5 min`), provisioning reopens automatically (controllable via `IoTAPS.setConfigTimeout(ms)` and `IoTAPS.setConfigSkipLimit(n)`). Holding the board's BOOT/FLASH button for 5–10 seconds forgets saved Wi-Fi credentials and enters setup mode.

---

## Signed Over-the-Air (OTA) Updates

Every OTA deployment carries size, SHA-256 hash, template ID (`IOTAPS_TEMPLATE_ID`), and Ed25519 platform signature verification before activation. A board built with the platform's signing keys (the library zip the console serves) checks the signature before it downloads anything. The signature covers the image, its device type, its version, and whether IoTAPS was asked for an older image than the board runs (the console marks such a downgrade itself). An older image without that mark is refused, so an old update order sent again cannot take a board back.

On the ESP32 family a new firmware runs on trial (ESP-IDF's app rollback, which Arduino-ESP32 builds its bootloaders with). It is kept once it reaches IoTAPS. It goes back to the previous firmware if it restarts before that, if it cannot reach IoTAPS in 10 minutes with the network up (an hour in all), or if it crash-loops (3 crash restarts in a row, each within 2 minutes of starting) before it has once run 2 minutes. The previous firmware then reports why (`ota_status`: `failed: rolled back: …`). For this the library defines Arduino-ESP32's `verifyRollbackLater()`, so a sketch must not define it too. A firmware another updater installed (ArduinoOTA) is kept at once, as before. Other boards report a crash loop (`crash_loop`) and keep the new firmware.

| Board Family | Header | Artifact Format | Rollback Protection |
|---|---|---|---|
| **ESP32 family** | Built-in | Application `.bin` | Trial: kept once it reaches IoTAPS, back to the previous firmware if it crashes or cannot reach IoTAPS |
| **ESP8266** | Built-in | Application `.bin` | Dual-partition OTA slot; a crash loop is reported. A 1 MB module (ESP-01) holds no second image, so it is updated over USB |
| **Pico W / Pico 2 W** | Built-in (FS layout) | Application `.bin` | Core updater; a crash loop is reported |
| **Portenta H7, GIGA R1 WiFi, Opta** | `<IoTAPSMcuboot.h>` | Signed `.bin` (MCUboot) | Trial rollback: 10 minutes with the network up, an hour in all |
| **UNO R4 WiFi** | `<IoTAPSUnoR4Ota.h>` | Arduino `.ota` | — |
| **MKR WiFi 1010, Nano 33 IoT** | `<IoTAPSSamdOta.h>` | Plain exported `.bin` (SNU) | Loader prefix verification |
| **Nano RP2040 Connect** | `<IoTAPSNanoRp2040Ota.h>` | Exported `.bin` (SFU) | Loader prefix verification |

Use lifecycle hooks (`iotapsOtaAllowed()`, `iotapsConsoleAllowed()`, `iotapsOtaFailed()`) in industrial applications to defer updates until machinery is in a safe idle state.

---

## Datastreams, Events, Metadata & Diagnostics

- **Grouped & Multi-Value Datastreams:** `IoTAPS.virtualWrite(V3, x, y, z)`, `IoTAPS.virtualWriteNow(V1, val)`, and `IoTAPS.beginGroup(epochMs)` / `IoTAPS.endGroup()`.
- **Timers:** `IoTAPSTimer` (`setInterval`, `setTimeout`, `setTimer`, `changeInterval`, `remainingTime`, `executeNow`, `toggle`, `enableAll`, `disableAll`) and inline macros `IOTAPS_EVERY_N_MILLIS / SECONDS / MINUTES / HOURS`.
- **Events:** `IoTAPS.logEvent("code", "message")`, `resolveEvent("code")`, `resolveAllEvents()` (queues up to 16 events offline).
- **Dynamic Widget Properties:** `IoTAPS.setProperty(V1, "label", "Pump")` (`label`, `color`, `disabled`, `hidden`, `on_label`, `off_label`, `menu_labels`).
- **Metadata & Local Time:** `IOTAPS_METADATA(field)`, `syncMetadata()`, `setMetadata()`, timezone-aware `IoTAPS.localTime()`, `IoTAPS.timeZone()`, and `param.asTimeInput()`.
- **Viewer Presence:** `IOTAPS_VIEWER_CONNECTED()`, `IOTAPS_VIEWER_DISCONNECTED()`, `IoTAPS.viewerConnected()`.
- **Structured Remote Logging:** `IoTAPS.log(IOTAPS_LOG_WARN, "message")` and `IoTAPS.logf(level, fmt, ...)` streamed to the console Logs tab at the configured log level (`IOTAPS_LOG_ERROR`, `IOTAPS_LOG_WARN`, `IOTAPS_LOG_INFO`, `IOTAPS_LOG_DEBUG`).
- **Interactive Serial Console (115200 baud):** Built-in commands `help`, `status`, `wifi`, `forget-wifi`, `restart`, `version`, `datastreams`, plus up to 8 custom commands via `IoTAPS.console().addCommand(...)`.

---

## Configuration Defaults

| Setting (`IoTAPSConfig`) | Purpose | Default |
|---|---|---|
| `heartbeatSeconds` | Periodic presence heartbeat (`10`–`3600` s) | `120 s` |
| `keepAliveSeconds` | MQTT keepalive interval (broker timeout is `1.5×`). IoTAPS's broker takes at most 300 s; a keepalive it refuses (CONNACK 2) gives way to 45 s | `45 s` |
| `tlsHandshakeSeconds` | Maximum TLS handshake wait | `15 s` |
| `tlsTrust` | What an ESP32 checks the broker's certificate with: `IOTAPS_TRUST_AUTO` (the YR intermediates) or `IOTAPS_TRUST_ROOTS` (ISRG Root X1 and X2 as given); see [TLS Trust](#tls-trust--root-certificates) | `IOTAPS_TRUST_AUTO` |
| `tcpTimeoutMs` | Maximum TCP socket connect wait | `5,000 ms` |
| `replyTimeoutMs` | Maximum wait per MQTT reply | `8,000 ms` |
| `linkTimeoutMs` | Silent-link reconnect watchdog (`-1` auto, `0` off) | Auto (`1.5× keepalive + 3× reply`) |
| `backgroundNetwork` | Run networking in dedicated RTOS task when available | `true` |
| `offlineRestartMs` | Optional reboot after extended cloud outage (`0` = never) | `0` (disabled) |
| `networkStuckMs` | Optional network-task watchdog (`0` = off) | `0` (disabled) |
| `lowMemoryRestart` | Restart cleanly after 10 minutes below the chip's memory floor (`false` = only report) | `true` |
| `tlsMemoryRestart` | Restart cleanly after five TLS memory failures in a row (`false` = only retry) | `true` |
| `watchdogSeconds` | Hardware watchdog on the network task: a task that has not come round for this long restarts the board (`0` = off) | `60 s` |
| `watchLoop` | Where the network runs inside `IoTAPS.run()`: watch `loop()` too (only for sketches that never wait longer than `watchdogSeconds`) | `false` |

Platform-level defaults configured in IoTAPS Cloud propagate automatically to connected devices over the retained device config topic unless explicitly overridden in sketch code.

---

## Examples

| Category | Examples |
|---|---|
| **Getting Started** | `DefineStyle`, `Basic`, `DeviceIdLogin`, `ConfigHeader` |
| **Provisioning** | `WifiSetup` (AP Hotspot), `BleSetup` (Bluetooth LE) |
| **Events, UI & Safeguards** | `DeviceEvents`, `Terminal`, `Hooks`, `EnergyMonitor` |
| **Wired & Cellular** | `Esp32Ethernet`, `EthernetW5500`, `MbedEthernet`, `CellularLTE`, `CellularGSM`, `AnyClient` |
| **Multi-Network Failover** | `FallbackEthernet`, `FallbackW5500`, `FallbackCellular` |
| **Opt-In OTA Loaders** | `McubootUpdate`, `UnoR4Update`, `SamdUpdate`, `NanoRp2040Update` |
| **AVR Serial Gateway** | `LinkUno`, `LinkGateway` |
| **Linux / Raspberry Pi** | `linux/examples/hello.cpp` (see [`linux/README.md`](linux/README.md)) |

---

## Linux & Raspberry Pi

Build native C++ device applications or the AVR serial gateway (`iotaps-gateway`) with OpenSSL on Linux and Raspberry Pi. See [`linux/README.md`](linux/README.md) for compilation and `systemd` service setup.

---

## Security & Support

- **Security:** Report vulnerabilities privately to [security@iotaps.com](mailto:security@iotaps.com). See `SECURITY.md` in the public repository.
- **Support:** Reach out at [support@iotaps.com](mailto:support@iotaps.com) or via the IoTAPS Cloud Console.

## License

Copyright 2026 IoTAPS. Licensed under the **Apache License, Version 2.0** — see [LICENSE](LICENSE) and [NOTICE](NOTICE) for full terms, trademark notice, and third-party dependency attributions.
