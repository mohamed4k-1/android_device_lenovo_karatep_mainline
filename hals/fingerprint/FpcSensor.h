/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <android-base/unique_fd.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace aidl::android::hardware::biometrics::fingerprint {

// Sensor geometry for FPC1022 / FPC1035 (HWID 0x0121).
constexpr int kFpcWidth = 112;
constexpr int kFpcHeight = 88;
constexpr size_t kFpcImageSize = static_cast<size_t>(kFpcWidth) * kFpcHeight;
constexpr int kFpcScale = 2;
constexpr int kFpcScaledWidth = kFpcWidth * kFpcScale;
constexpr int kFpcScaledHeight = kFpcHeight * kFpcScale;
constexpr size_t kFpcScaledImageSize = static_cast<size_t>(kFpcScaledWidth) * kFpcScaledHeight;

enum class CaptureStatus {
    kOk,
    kCancelled,
    kInsufficient,
    kError,
};

struct FpcConfig {
    std::string spidevPath = "/dev/spidev0.0";
    std::string gpiochipPath = "/dev/gpiochip0";
    uint32_t resetGpio = 8;
    uint32_t irqGpio = 9;
    uint32_t spiSpeedHz = 5000000;
};

class FpcSensor {
  public:
    FpcSensor() = default;
    ~FpcSensor();

    FpcSensor(const FpcSensor&) = delete;
    FpcSensor& operator=(const FpcSensor&) = delete;

    // Reads vendor.fingerprint.* properties and opens spidev + gpiochip.
    bool open();
    void close();
    bool isOpen() const;

    uint16_t hwid() const { return hwid_; }

    // Polls the sensor until finger presence matches |present| or |cancel| is set.
    // Returns false if cancelled or on unrecoverable I/O error.
    bool waitForFinger(bool present, const std::atomic<bool>& cancel, bool* ioError = nullptr);

    // Captures a single frame with ADC shift auto-tuning, restores default ADC
    // settings, and outputs a contrast-normalized, inverted 224x176 grayscale image.
    CaptureStatus captureImage(std::vector<uint8_t>* outScaled, const std::atomic<bool>& cancel);

    // Resets the sensor and restores default ADC parameters.
    bool reset();

  private:
    bool openLocked();
    void closeLocked();
    bool requestGpioLocked(uint32_t line, bool output, uint8_t initVal, const char* label,
                           ::android::base::unique_fd* outFd);
    bool setGpioLocked(int fd, uint8_t val);
    int getGpioLocked(int fd);
    bool spiTransferLocked(const uint8_t* tx, uint8_t* rx, size_t len);
    bool hwResetLocked();
    bool writeAdcLocked(uint8_t shift, uint8_t gain);
    bool queryFingerPresentLocked(uint16_t* outMask);
    bool readFrameLocked(uint8_t* outPixels);

    static void computeStats(const uint8_t* pixels, uint8_t* outMin, uint8_t* outMax,
                             double* outAvg, double* outStd);
    static void buildNormalizedImage(const uint8_t* raw, std::vector<uint8_t>* outScaled);

    mutable std::mutex mutex_;
    FpcConfig config_;
    ::android::base::unique_fd spiFd_;
    ::android::base::unique_fd chipFd_;
    ::android::base::unique_fd rstFd_;
    ::android::base::unique_fd irqFd_;
    uint16_t hwid_ = 0;
};

}  // namespace aidl::android::hardware::biometrics::fingerprint
