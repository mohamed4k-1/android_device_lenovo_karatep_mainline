# FPC1022/1035 Fingerprint AIDL V5 HAL (`karatep`)

Open-source Android AIDL V5 (`android.hardware.biometrics.fingerprint`) HAL
for Lenovo K6 Note's rear FPC1022/1035 capacitive sensor (`HWID = 0x0121`,
`112x88` @ 508 dpi) over `spi-gpio` (`/dev/spidev0.0`).

## Why `spi-gpio` and Class 1 (`CONVENIENCE`)

- BLSP2 QUP2 (`spi@7af6000`) is XPU-locked by TrustZone on `karatep`, and the
  stock `fpctzappfingerprint` relies on proprietary `/dev/qseecom` ABI.
- Mainline Linux 7.1.3 (`04cd61a`) exposes `gpio20..23` via `spi-gpio` as
  `/dev/spidev0.0` (`spidev.bufsiz=16384`), with active-low reset on `gpio8`
  and active-high IRQ on `gpio9`.
- Matching runs in userspace (`FeatureMatcher`), with no TEE/Keymint signing,
  so the sensor reports `SensorStrength::CONVENIENCE` (Class 1) and returns an
  empty `HardwareAuthToken` on success.

## Architecture

- `FpcSensor.*`: C++ port of the hardware-verified `fpc1022_spi.c` protocol
  from `nura-lenovo-karatep` (`0x20`/`0xD4` presence query, `0xC0`/`0xC4`
  capture with shift auto-tuning, bilinear 2x upscale to `224x176`).
- `FeatureMatcher.*`: zero-dependency C++ oriented FAST-9 + 256-bit rotated
  BRIEF matcher with Lowe ratio test and angular-consistency clustering
  (replaces `libfprint` + OpenCV SIGFM without adding OpenCV to Android).
- `TemplateStore.*`: atomic per-user storage in
  `/data/vendor_de/<userId>/fpdata/templates.bin`.
- `Fingerprint.*` / `Session.*`: AIDL V5 `IFingerprint` / `ISession` service
  with a per-session worker thread, cancellation flag, and timed/permanent
  lockout tracking.

## Properties

| Property | Default | Purpose |
|----------|---------|---------|
| `vendor.fingerprint.spidev` | `/dev/spidev0.0` | SPI device node |
| `vendor.fingerprint.gpiochip` | `/dev/gpiochip0` | GPIO chip node |
| `vendor.fingerprint.reset_gpio` | `8` | Active-low reset GPIO line |
| `vendor.fingerprint.irq_gpio` | `9` | Active-high IRQ GPIO line |
| `vendor.fingerprint.spi_speed_hz` | `5000000` | SPI clock in Hz |
| `vendor.fingerprint.match_threshold` | `10` | Minimum angularly consistent match cluster |

## Status

Not yet built or tested on Android 17 hardware. `FeatureMatcher` and
`TemplateStore` should be smoke-tested and `vendor.fingerprint.match_threshold`
tuned against real captures from the sensor.
