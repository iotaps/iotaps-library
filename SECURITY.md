# Security Policy

IoTAPS treats device security, transport encryption, and firmware integrity as foundational requirements.

## Supported Versions

| Version | Supported |
|---|---|
| `1.0.x` | Yes |

## Security Architecture Highlights

- **Mandatory TLS Verification:** All MQTT connections use port 8883 with X.509 certificate chain and hostname verification enabled. Plaintext MQTT is intentionally unsupported.
- **Per-Device Credentials & Rotation:** Each device authenticates with a unique device key (`IOTAPS_DEVICE_SECRET`), supports remote secret rotation without reflashing, and never logs credentials even when `IOTAPS_DEBUG` is enabled.
- **Cryptographically Signed OTA:** Firmware updates are verified against Ed25519 platform signatures, SHA-256 checksums, exact payload size, and device template ID before activation.

## Reporting a Vulnerability

**Do not report security vulnerabilities through public GitHub issues.**

Please email **[security@iotaps.com](mailto:security@iotaps.com)** with:
- A clear description of the vulnerability and potential impact
- Affected library version, board family, and Arduino core / PlatformIO version
- Minimal reproduction steps or proof-of-concept sketch

### Response Timeline

- **Acknowledgment:** Within 2 business days
- **Initial Triage & Severity Assessment:** Within 5 business days
- **Coordinated Disclosure:** We will coordinate a patch release and advisory credit once remediated
