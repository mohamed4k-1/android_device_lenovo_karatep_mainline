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
| Touch | | FocalTech `edt-ft5x06` (`0x38`) + `ts_vkeys` |
| Keys | | Volume Up (`tlmm 91`), Volume Down (`pm8937_resin`) |
| Audio | | `msm8937-qdsp6` / `wcd_codec` configured; `aw87319` SPK PA & UCM profile pending Stage 5 |
| Wi-Fi / Bluetooth | | `wcn3620` / WCNSS configured; needs firmware blobs (`FIRMWARE.md`) |
| Camera | no | Pending later bringup stage |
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
| `input: ft5x06: Force input device name to "focaltech"` | Consistent device name for `ts_vkeys` | `mi89xx-mainline` |
| `drm/panel: msm89x7-generated: Add Lenovo K6 Note (karatep) panels` | Generated DRM DSI video panel drivers | `k6_4.9` DTSI |
| `arm64: dts: qcom: msm8937: Add Lenovo K6 Note (karatep)` | Board DTS (`<0xb 0x2>`, `<0xb 0x4>`) | `k6_4.9` DTS |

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
- `aw87319` speaker amplifier (`blsp2_i2c1` `0x58`), `fpc1020` fingerprint
  sensor, `sx9310` SAR sensor, notification green LED (`pmi8950_pwm`),
  and cameras require follow-up enablement after initial boot.
- `TODO(maintainer)`: verify `ts_vkeys` virtual key hits and capture a
  board-specific `alsa-ucm-conf` profile for `lenovo-karatep`.
