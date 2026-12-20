# Contributing to IoTAPS Library

Thank you for your interest in improving **IoTAPS Library**. We welcome bug reports, documentation improvements, board presets, and pull requests.

## Before You Start

- Review the [Code of Conduct](CODE_OF_CONDUCT.md).
- For major architectural changes, new board adapters, or protocol proposals, please open an issue first to align on design and memory constraints.
- For security vulnerabilities, follow [SECURITY.md](SECURITY.md) instead of opening a public issue or PR.

## Engineering Standards

1. **Always Verify TLS:** Never disable certificate verification (`setInsecure()` or plaintext fallbacks).
2. **Non-Blocking Design:** Every network, DNS, TLS, and storage wait must be bounded so `loop()` and user timers keep running during outages.
3. **Flash & RAM Discipline:** Keep optional adapters, portals, and OTA loaders opt-in via dedicated headers so minimal sketches remain compact on constrained MCUs.
4. **Zero Secrets in Examples:** Never commit real device IDs, device keys, Wi-Fi passwords, or private CA keys.
5. **Version & Manifest Alignment:** Keep `library.properties`, `library.json`, `src/IoTAPS.h`, `src/IoTAPSLink.h`, and `CHANGELOG.md` synchronized.

## Submitting a Pull Request

1. Fork the repository and create a focused branch from `main`.
2. Keep changes minimal, well-scoped, and clearly explained in the PR description.
3. Verify compilation on affected board targets (Arduino CLI / PlatformIO) with warnings enabled.
4. Confirm `arduino-lint` passes cleanly on your branch.

## License for Contributions

Under Section 5 of the **Apache License, Version 2.0** ([LICENSE](LICENSE)), any contribution intentionally submitted for inclusion in this repository is licensed under the Apache License 2.0 without any additional terms or conditions.
