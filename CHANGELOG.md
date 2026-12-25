# Changelog

All notable changes to **IoTAPS Library** are documented in this file.
This project follows [Semantic Versioning](https://semver.org/).

## 1.0.1 — 2026-12-25

- **Sketch-level broker default overrides:** `#define IOTAPS_DEFAULT_HOST`, `#define IOTAPS_DEFAULT_PORT`, and `#define IOTAPS_DEFAULT_ROOT_CA` placed above `#include <IoTAPS.h>` now propagate reliably across translation units (including multi-file sketches, 4-argument `begin()`, `IoTAPSConfig` with default fields, and USB setup protocol 2), while explicit `IoTAPSConfig` fields retain highest priority.
- **Default TLS port resolution:** `IoTAPSConfig::port` now defaults to `0` (inherit `IOTAPS_DEFAULT_PORT` / `8883`) so custom port defaults in sketches or `Defaults.h` are no longer masked by `8883`.

## 1.0.0 — 2026-12-20

Initial public release of **IoTAPS Library v1.0.0**.

- **Zero-boilerplate onboarding:** Connect with `#define` credentials (`IOTAPS_FIRMWARE`, `IOTAPS_TEMPLATE_ID`, `IOTAPS_DEVICE_ID`, `IOTAPS_DEVICE_SECRET`) and built-in broker/TLS defaults.
- **Verified MQTT over TLS:** Mandatory TLS 1.2+ certificate verification on port 8883 across Wi-Fi, Ethernet, Cellular (GSM/LTE), Linux, and AVR serial gateways.
- **Datastreams & real-time control:** Bi-directional telemetry (`virtualWrite`, `virtualWriteNow`, timestamped `beginGroup`/`endGroup`), dashboard commands (`IOTAPS_WRITE`, `IOTAPS_WRITE_DEFAULT`), and `syncVirtual`/`syncAll`.
- **Resilient WAN connectivity:** Non-blocking background networking on RTOS boards, bounded waits, 45 s MQTT keepalive, 15 s TLS handshake timeout, multi-network failover with automatic failback, and ESP32 contiguous TLS memory management.
- **Offline continuity:** Flash-backed offline telemetry buffering (NVS on ESP32, LittleFS on ESP8266/RP2040) with automatic oldest-segment rotation and power-loss command state restoration.
- **Field provisioning:** Zero-code Wi-Fi provisioning via AP Hotspot (`<IoTAPSWifiSetup.h>`), Bluetooth LE (`<IoTAPSBleSetup.h>`), USB Serial setup, and automatic Wi-Fi recovery.
- **Signed OTA updates:** Cryptographically verified over-the-air updates (Ed25519 signature + SHA-256 integrity + template match check) with rollback protection where supported.
- **Fleet operations & diagnostics:** Events (`logEvent`/`resolveEvent`), dynamic widget properties (`setProperty`), device metadata (`IOTAPS_METADATA`), timezone-aware local time (`localTime`), live viewer callbacks, secret rotation, structured remote logging (`error`/`warn`/`info`/`debug`), status LED & button presets, timers (`IoTAPSTimer`, `IOTAPS_EVERY_N_*`), and interactive serial diagnostics console.
