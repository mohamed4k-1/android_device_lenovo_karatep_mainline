# Android device tree for Lenovo K6 Note (karatep) running mainline kernel

Lenovo K6 Note (`karatep` / `K53a48`, Qualcomm MSM8937 + PMI8950,
1080x1920 video mode display, 4000 mAh battery) running LineageOS 24.0
with a mainline Linux 7.1.x kernel booted via `lk2nd`.

## Status

Initial Stage 1-2 bringup (`TARGET_INITIAL_BRINGUP := true`, permissive SELinux).

| Feature | Works | Notes |
|---------|-------|-------|
| Boot | | Initial bringup, untested on hardware |
| Display | | Panel drivers generated (`hx8399c-tm`, `hx8399c-yas`, `ili7807d-djn`, `nt35596-tm`); `pmi8950_wled` backlight |
| Touch | | FocalTech `edt-ft5x06` (`0x38`) with kernel capacitive nav keys (`focaltech.kl`) |
| Keys | | Volume Up (`tlmm 91`), Volume Down (`pm8937_resin`) |
| Audio | | `msm8937-qdsp6` / `wcd_codec` configured; `aw87319` SPK PA & UCM profile pending verification |
| Wi-Fi / Bluetooth | | `wcn3620` / WCNSS configured (`wcn36xx` closed-loop TX power fix in kernel); needs firmware blobs (`FIRMWARE.md`) |
| Camera | | Front `imx219` + rear `s5k3p3` (`s5k2xx`) + `dw9767` VCM (`dw9768`) + dual-tone flash LED labels wired in kernel (`msm89x7/7.1.3`); untested on Android 17 |
| Fingerprint | | `hals/fingerprint` AIDL V5 service over `spi-gpio` `/dev/spidev0.0` (`CONVENIENCE` / Class 1, pure-C++ matcher); untested on Android 17 |
| Sensors | | `qcom_smgr` accel, gyro, mag, prox, and secondary ALS wired in kernel (`vendor.sensors.wait_for_sensors=5`) |
| Modem | no | Suppressed via `vendor.remoteproc.4080000_remoteproc.ignore=1` during bringup |
| Charging | | `qcom-smbchg` + `pmi8950_fg` configured (`4000 mAh`) |

## Before flashing the Android build

1. Ensure stock bootloader and partition table are intact (non-dynamic
   GPT: `system`, `preload`, `oem`, `userdata`).
2. `boot.img` and `recovery.img` carry `lk2nd-msm8952.img` prepended
   automatically by `mkbootimg.mk`.

## Additional repositories required to build

| Path | Source |
|------|--------|
| `kernel/mainline/msm89x7-mainline` | https://github.com/mohamed4k-1/linux (branch: `msm89x7/7.1.3`) |
| `external/lk2nd` | https://github.com/mohamed4k-1/android_external_lk2nd (branch: `lineage-24.0`) |
| `device/mainline/common` | https://github.com/me-cafebabe-aosp-mainline/android_device_mainline_common (`lineage-24.0`) |
| `device/mainline/qcom-common` | https://github.com/me-cafebabe-aosp-mainline/android_device_mainline_qcom-common (`lineage-24.0`) |
| `kernel/mainline/configs` | https://github.com/me-cafebabe-aosp-mainline/android_kernel_mainline_configs (`lineage-24.0`) |

## Kernel

Uses the required Android mainline patches from
`device/mainline/common/docs/KERNEL_PATCHES.md` on `msm89x7/7.1.3`:

| Commit | Purpose | Source |
|--------|---------|--------|
| `ANDROID: usb: gadget: configfs: Add Uevent to notify userspace` | ConfigFS USB state notifications | AOSP `android-mainline` |
| `ANDROID: mm/memfd-ashmem-shim: Introduce shim layer` | Ashmem ioctl shim on memfd | AOSP `android-mainline` |
| `ANDROID: mm: shmem: Use memfd-ashmem-shim ioctl handler` | Wire shim ioctl handler (`MEMFD_CREATE` only) | AOSP `android-mainline` |
| `input: ft5x06: Force input device name to "focaltech"` | Consistent device name for `focaltech.kl` | `mi89xx-mainline` |
| `Input: edt-ft5x06: expose karatep capacitive navigation keys` | Reports `KEY_APPSELECT`, `KEY_HOME`, `KEY_BACK` directly | `msm89x7/7.1.3` (`5476159`) |
| `drm/panel: msm89x7-generated: Add Lenovo K6 Note (karatep) panels` | Generated DRM DSI video panel drivers | `k6_4.9` DTSI |
| `arm64: dts: qcom: msm8937: Add Lenovo K6 Note (karatep)` | Board DTS (`<0xb 0x2>`, `<0xb 0x4>`) | `k6_4.9` DTS |
| `wifi: wcn36xx: disable closed-loop TX power control on lenovo,karatep` | Fixes WCN3620 802.11n TX frame loss | `msm89x7/7.1.3` (`7c6dacf`) |
| `iio: qcom_smgr: expose secondary ambient light sensor on prox-light` | Exposes ambient light sensor channel | `msm89x7/7.1.3` (`45e9bc1`) |
| `arm64: dts: qcom: msm8937-lenovo-karatep: enable rear camera (s5k3p3)` | Rear `s5k3p3sx` sensor + `dw9767` VCM (`b5db6e5`) | `msm89x7/7.1.3` (`860c456`) |
| `arm64: dts: qcom: msm8937-lenovo-karatep: add spi-gpio bus for FPC sensor` | Exposes `/dev/spidev0.0` (BLSP2 QUP2 is TZ-locked) | `msm89x7/7.1.3` (`04cd61a`) |
| `arm64: dts: qcom: msm8937-lenovo-karatep: fix camera sensor rotations` | Front `90` / rear `270` DT rotations | `msm89x7/7.1.3` (`ba2b1ef`) |
| `arm64: dts: qcom: msm8937-lenovo-karatep: fix dual-tone flash LED labels` | Labels `amber:flash` (`led@0`) and `white:torch` (`led@1`) | `msm89x7/7.1.3` (`084afd5`) |

## Partitions

Physical GPT layout (no dynamic partitions / no super):

- `boot`: 64 MiB (`lk2nd` + Android `boot` header v2)
- `recovery`: 64 MiB (`lk2nd` + Android `recovery` header v2)
- `system`: 3.5 GiB (EROFS / ext4)
- `preload`: 400 MiB mounted as `/vendor` (EROFS with ZSTD compressed kernel modules)
- `oem`: 64 MiB mounted as `/metadata`
- `cache`: 256 MiB
- `userdata`: ~24.5 GiB

## Build

    breakfast karatep_mainline
    m

## Known issues

- Proprietary firmware blobs (`adsp`, `modem`, `wcnss`, `venus`, `a506_zap`)
  are not included; follow `device/mainline/qcom-common/docs/FIRMWARE.md`.
- `fpc1022/1035` fingerprint sensor has working `/dev/spidev0.0` access
  via `spi-gpio` (`gpio20..23`, `spidev.bufsiz=16384`, `gpio8` reset,
  `gpio9` IRQ), verified on Linux 7.1.3. `hals/fingerprint` implements a
  Class 1 (`CONVENIENCE`) AIDL V5 HAL with a pure-C++ oriented-BRIEF
  matcher, not yet built or tuned on Android 17 hardware (SELinux rules
  will also be needed before enforcing).
- `sx9310` SAR sensor and notification green LED (`pmi8950_pwm`) require
  follow-up enablement.
- Rear camera (`s5k3p3` + `dw9767` VCM), `focaltech.kl` capacitive nav
  keys, and `spidev` config are synced from Linux 7.1.3 / Nura and have
  not yet been built or verified on Android 17 hardware.
- `wcn36xx` Wi-Fi fix (`7c6dacf`), `a5xx` GPU reset/OPP fixes, and
  `400 kHz` I2C are inherited from `msm89x7/7.1.3` and verified on Linux
  7.1.3; they have not yet been tested in an Android 17 build.
- `TODO(maintainer)`: verify `focaltech.kl` capacitive key events and
  capture/verify the board-specific `alsa-ucm-conf` profile for
  `lenovo-karatep`.
