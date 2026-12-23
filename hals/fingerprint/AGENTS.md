# AGENTS.md - hals/fingerprint

Device-local AIDL V5 fingerprint HAL for Lenovo K6 Note (`karatep`).

## Hard rules

- Never claim `SensorStrength::STRONG` or forge a TEE-signed
  `HardwareAuthToken`. Matching runs in userspace without TrustZone.
- Always restore default ADC `shift=6, gain=2` after each capture so
  finger-present queries remain consistent.
- Do not add OpenCV, `glib`, or proprietary blobs here.
- Add SELinux policy for `hal_fingerprint_default` access to
  `/dev/spidev0.0`, `/dev/gpiochip0`, and `/data/vendor_de/<user>/fpdata`
  before switching `BoardConfig.mk` from permissive to enforcing.
- `android.hardware.biometrics.fingerprint` is frozen at V5 on
  `lineage-24.0`; keep `fingerprint-karatep.xml` and `Android.bp` in sync.
