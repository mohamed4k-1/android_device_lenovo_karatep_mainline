# Android device tree for Lenovo K6 Note (karatep) running mainline kernel

Lenovo K6 Note (`karatep` / `K53a48`, Qualcomm MSM8937 + PMI8950,
1080x1920 video mode display, 4000 mAh battery) running LineageOS 24.0
with a mainline Linux 7.1.x kernel booted via `lk2nd`.

## Status

Initial Stage 1-2 bringup (`TARGET_INITIAL_BRINGUP := true`, permissive SELinux).

| Feature | Works | Notes |
|---------|-------|-------|
| Boot | yes | Boots Android 17 (`CP2A.260605.016`, kernel `7.1.3-msm89x7`) cleanly via `lk2nd` |
| Display | yes | `nt35596-tm` verified live (1080x1920 @ 60 Hz, `sysmem` required for Adreno 505); `vendor.hwc.drm.scale_with_gpu=1` enables DPU `DEVICE` overlays |
| Touch | yes | FocalTech `edt-ft5x06` (`0x38`, 400 kHz I2C) + capacitive nav keys (`focaltech.kl`) verified live |
| Keys | | Volume Up (`tlmm 91`), Volume Down (`pm8937_resin`) |
| Audio | | `msm8937-qdsp6` / `wcd_codec` configured; `aw87319` SPK PA & UCM profile pending verification |
| Wi-Fi / Bluetooth | yes | Wi-Fi (`wcn3620`, `7c6dacf` closed-loop TX fix) verified working; needs firmware blobs (`FIRMWARE.md`) |
| Camera | partial | Both cameras (`s5k3p3` rear + `dw9767` VCM, `imx219` front) and flash LEDs (`amber:flash`, `white:torch`) enumerate; image quality still needs tuning |
| Fingerprint | yes | `hals/fingerprint` AIDL V5 over `spi-gpio` `/dev/spidev0.0` (`CONVENIENCE` / Class 1); enrollment and unlock verified live (`kFastThreshold=10`) |
| Sensors | yes | All 5 `qcom_smgr` IIO sensors (`accel`, `gyro`, `mag`, `prox`, `qcom-smgr-light`) live in `sensorservice` |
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
| `drm/msm: tear down legacy shared GPU VMAs on last handle close` | Fixes ~2.65 GiB scanout BO / `Shmem` leak on shared VM | `msm89x7/7.1.3` (`c168a22e`) |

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
- `fpc1022/1035` fingerprint HAL (`hals/fingerprint`) is Class 1
  (`CONVENIENCE`, no TEE/Keymint attestation). Enrollment and unlock work
  live on Android 17 (`kFastThreshold=10` extracts 26-155 features per
  press); re-enrolling after updating from `kFastThreshold=14` improves
  hit rate. SELinux policy is still needed before switching from
  permissive to enforcing.
- `sx9310` SAR sensor and notification green LED (`pmi8950_pwm`) require
  follow-up enablement.
- Both cameras (`s5k3p3` rear + `dw9767` VCM, `imx219` front) enumerate
  in `media.camera`, but camera image quality still needs tuning.
- Adreno 505 requires `vendor.mesa.fd.mesa.debug=sysmem` (set by
  `msm_drm_quirks`); clearing it to test GMEM caused visual glitches and
  worse `SystemUI` latency.
- `vendor.hwc.drm.scale_with_gpu=1` fixed `10,338 / 15,942` failed DRM
  atomic tests (`Composition efficiency: 19.2% -> 68.7%`, `SystemUI`
  jank `54% -> 34%`). A single screen freeze was observed right after a
  live `wm density 400` reload; monitor stability on fresh builds.
- `TODO(maintainer)`: verify/tune the board-specific `alsa-ucm-conf`
  profile for `lenovo-karatep`.
