# IoTAPS Library on Linux and Raspberry Pi

Run the same **IoTAPS Library v1.0.0** C++ API natively on Linux and Raspberry Pi. Transport security uses **OpenSSL** with mandatory certificate chain and hostname verification on port 8883.

## Build Prerequisites

```sh
sudo apt install g++ make libssl-dev
arduino-cli lib install MQTT ArduinoJson    # or place them in ~/Arduino/libraries
make -C linux                               # builds build/libiotaps.a, build/iotaps-hello, build/iotaps-gateway
```

Set `ARDUINO_LIBS=/path/to/libraries make -C linux` if `MQTT` and `ArduinoJson` are installed in a custom directory.

## Custom Linux Applications

Implement `setup()` and `loop()` as in [`examples/hello.cpp`](examples/hello.cpp) and link against `build/main.o`, `build/libiotaps.a`, `-lssl -lcrypto -lpthread`. Start with `IoTAPS.begin(nullptr, nullptr, config)` so the operating system manages the network interface.

- **Credentials:** Configure via `IoTAPSConfig`, environment variables (`IOTAPS_DEVICE_ID` and `IOTAPS_SECRET`, with optional `IOTAPS_HOST`, `IOTAPS_PORT`, and `IOTAPS_ROOT_CA` overrides), or `$IOTAPS_STATE_DIR/iotaps-connection.json` (mode `0600`). Explicit broker variables (`IOTAPS_CLIENT_ID`, `IOTAPS_USERNAME`, `IOTAPS_PASSWORD`, `IOTAPS_TOPIC`) are also supported.
- **Process Supervision:** Calling `IoTAPS.restart()` exits with status code `3`; run under `systemd` with `Restart=always`.
- **Firmware Updates:** Managed via your standard Linux package or deployment pipeline (`fw_features` reports `no-ota`).
- **System Telemetry:** Reports `uptime_s` and available system memory (`free_heap_bytes`).

## Serial Gateway for AVR Boards (Uno, Nano, Mega)

Boards without sufficient RAM for TLS run `<IoTAPSLink.h>` (included automatically by `<IoTAPS.h>` on AVR) and connect over USB serial to `iotaps-gateway`, which handles MQTT/TLS and holds device credentials securely:

```sh
IOTAPS_DEVICE_ID=dev_7k2m9qx4hp IOTAPS_SECRET=<device-key> \
  ./build/iotaps-gateway --port /dev/ttyACM0 --baud 115200
```

- Run one gateway instance per serial board; the AVR board never stores credentials.
- Presence follows the board's 5-second serial keepalive ping; after 15 seconds of silence, the gateway marks the device offline until the board responds again.
- Commands retry up to 5 times (1 second apart) until acknowledged (text payloads up to 80 characters).
- **systemd Service:** Install the binary to `/usr/local/bin/iotaps-gateway`, copy `linux/iotaps-gateway@.service` to `/etc/systemd/system/`, create `/etc/iotaps/ttyACM0.env` (`chmod 600`), and run:

```sh
sudo systemctl enable --now iotaps-gateway@ttyACM0
```

See `src/iotaps/link/LinkCodec.h` for the serial link framing specification.
