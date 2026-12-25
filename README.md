# IoTAPS Library

[![Version](https://img.shields.io/badge/version-1.0.1-0a6b63.svg)](CHANGELOG.md)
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
2. Search for **IoTAPS** and install **IoTAPS** (`v1.0.1`).
3. When prompted, accept the dependencies: **MQTT** (by Joel Gaehwiler, `>= 2.5.2`) and **ArduinoJson** (by Benoit Blanchon, `^7.2.1`).

### PlatformIO

Add IoTAPS and its dependencies to `platformio.ini`:

```ini
lib_deps =
  IoTAPS @ ^1.0.1
  256dpi/MQTT @ ^2.5.2
  bblanchon/ArduinoJson @ ^7.2.1
```

### IoTAPS Cloud Console ZIP (Private CA / Signed OTA Keys)

You can also download the pre-configured ZIP from **IoTAPS Cloud → Library** (which embeds your deployment's broker host, root certificates, and Ed25519 OTA signing keys in `src/iotaps/Defaults.h`) and install it via **Sketch → Include Library → Add .ZIP Library...**.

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

> **Partition Scheme Note (ESP32-C3, ESP32-C6, ESP32-S3 with BLE, or Dual TLS):**
> Select **Tools → Partition Scheme → Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)** in Arduino IDE, or add `board_build.partitions = min_spiffs.csv` in `platformio.ini`. Classic 4 MB ESP32 boards using `<IoTAPSBleSetup.h>` require **Huge APP (3MB No OTA)** or an 8 MB flash module to retain OTA.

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

- **Offline Telemetry Buffering:** Readings taken while offline are stored in flash (up to 8 KB in NVS on ESP32; up to 64 KB in LittleFS on ESP8266 & Pico W) and uploaded oldest-first with `measured_at` timestamps upon reconnection. Oldest segments rotate automatically when full (`config.offlineStoreKb = 0` disables).
- **Power-Loss Command Restore:** Latest command values per key are persisted in flash (`restoreCommands`) and replayed to `IOTAPS_WRITE` handlers at boot before network connectivity is established.
- **No Unintended Restarts:** Transient Wi-Fi or broker outages never reboot the MCU (`offlineRestartMs = 0` and `networkStuckMs = 0` by default).

---

## Wi-Fi Provisioning & Recovery

| Board Family | Header | Provisioning Experience |
|---|---|---|
| **ESP32-S3, ESP32-C3, ESP32-C6** | `<IoTAPSBleSetup.h>` | Bluetooth LE provisioning from the IoTAPS Cloud Connect tab (Chrome / Android / Desktop); continues retrying saved Wi-Fi concurrently and closes BLE automatically on reconnect. |
| **ESP32, ESP32-S2, ESP8266, Pico W / 2 W** | `<IoTAPSWifiSetup.h>` | Opens AP Hotspot `IoTAPS-<device ID>` with captive portal at `http://192.168.4.1` protected by a 6-digit setup code; alternates 10 min portal / 5 min Wi-Fi retry. |
| **All USB-capable boards** | Built-in | USB Web Serial setup from the device's **Connect** tab. |

If Wi-Fi drops for `setupAfterMs` (default `5 min`), provisioning reopens automatically (controllable via `IoTAPS.setConfigTimeout(ms)` and `IoTAPS.setConfigSkipLimit(n)`). Holding the board's BOOT/FLASH button for 5–10 seconds forgets saved Wi-Fi credentials and enters setup mode.

---

## Signed Over-the-Air (OTA) Updates

Every OTA deployment carries size, SHA-256 hash, template ID (`IOTAPS_TEMPLATE_ID`), and Ed25519 platform signature verification before activation:

| Board Family | Header | Artifact Format | Rollback Protection |
|---|---|---|---|
| **ESP32 family, ESP8266** | Built-in | Application `.bin` | Dual-partition OTA slot |
| **Pico W / Pico 2 W** | Built-in (FS layout) | Application `.bin` | Core updater |
| **Portenta H7, GIGA R1 WiFi, Opta** | `<IoTAPSMcuboot.h>` | Signed `.bin` (MCUboot) | Automatic 10-minute trial rollback |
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
| `keepAliveSeconds` | MQTT keepalive interval (broker timeout is `1.5×`) | `45 s` |
| `tlsHandshakeSeconds` | Maximum TLS handshake wait | `15 s` |
| `tcpTimeoutMs` | Maximum TCP socket connect wait | `5,000 ms` |
| `replyTimeoutMs` | Maximum wait per MQTT reply | `8,000 ms` |
| `linkTimeoutMs` | Silent-link reconnect watchdog (`-1` auto, `0` off) | Auto (`1.5× keepalive + 3× reply`) |
| `backgroundNetwork` | Run networking in dedicated RTOS task when available | `true` |
| `offlineRestartMs` | Optional reboot after extended cloud outage (`0` = never) | `0` (disabled) |
| `networkStuckMs` | Optional network-task watchdog (`0` = off) | `0` (disabled) |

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
