/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "KaratepFingerprint"

#include "FpcSensor.h"

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

namespace aidl::android::hardware::biometrics::fingerprint {
namespace {

constexpr uint8_t kCmdFingerQuery = 0x20;
constexpr uint8_t kCmdCaptureImage = 0xC0;
constexpr uint8_t kCmdReadImage = 0xC4;

constexpr uint8_t kRegReadClrIrq = 0x1C;
constexpr uint8_t kRegAdcShiftGain = 0xA0;
constexpr uint8_t kRegPxlCtrl = 0xA8;
constexpr uint8_t kRegFngrPresent = 0xD4;
constexpr uint8_t kRegHwid = 0xFC;

constexpr uint8_t kDefaultShift = 6;
constexpr uint8_t kDefaultGain = 2;
constexpr uint8_t kDefaultPxlCtrl = 0x1E;

constexpr double kTouchStdOff = 3.0;
constexpr int kFingerOnPopcount = 10;
constexpr int kFingerOffPopcount = 1;
constexpr int kFingerPollIntervalMs = 150;

void sleepInterruptibleMs(int totalMs, const std::atomic<bool>& cancel) {
    constexpr int kStepMs = 15;
    int remaining = totalMs;
    while (remaining > 0 && !cancel.load()) {
        int slice = std::min(remaining, kStepMs);
        std::this_thread::sleep_for(std::chrono::milliseconds(slice));
        remaining -= slice;
    }
}

}  // namespace

FpcSensor::~FpcSensor() {
    close();
}

bool FpcSensor::open() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (spiFd_.ok() && rstFd_.ok() && irqFd_.ok()) {
        return true;
    }
    return openLocked();
}

void FpcSensor::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    closeLocked();
}

bool FpcSensor::isOpen() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return spiFd_.ok() && rstFd_.ok() && irqFd_.ok();
}

void FpcSensor::closeLocked() {
    irqFd_.reset();
    rstFd_.reset();
    chipFd_.reset();
    spiFd_.reset();
    hwid_ = 0;
}

bool FpcSensor::requestGpioLocked(uint32_t line, bool output, uint8_t initVal, const char* label,
                                  ::android::base::unique_fd* outFd) {
    struct gpiohandle_request req {};
    req.lineoffsets[0] = line;
    req.flags = output ? GPIOHANDLE_REQUEST_OUTPUT : GPIOHANDLE_REQUEST_INPUT;
    req.default_values[0] = initVal;
    req.lines = 1;
    std::strncpy(req.consumer_label, label, sizeof(req.consumer_label) - 1);

    if (ioctl(chipFd_.get(), GPIO_GET_LINEHANDLE_IOCTL, &req) < 0) {
        PLOG(ERROR) << "GPIO_GET_LINEHANDLE_IOCTL failed for line " << line;
        return false;
    }
    outFd->reset(req.fd);
    return true;
}

bool FpcSensor::setGpioLocked(int fd, uint8_t val) {
    struct gpiohandle_data data {};
    data.values[0] = val ? 1 : 0;
    return ioctl(fd, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &data) >= 0;
}

int FpcSensor::getGpioLocked(int fd) {
    struct gpiohandle_data data {};
    if (ioctl(fd, GPIOHANDLE_GET_LINE_VALUES_IOCTL, &data) < 0) {
        return -1;
    }
    return data.values[0];
}

bool FpcSensor::spiTransferLocked(const uint8_t* tx, uint8_t* rx, size_t len) {
    struct spi_ioc_transfer tr {};
    tr.tx_buf = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(tx));
    tr.rx_buf = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(rx));
    tr.len = static_cast<uint32_t>(len);
    tr.speed_hz = config_.spiSpeedHz;
    tr.bits_per_word = 8;

    if (ioctl(spiFd_.get(), SPI_IOC_MESSAGE(1), &tr) < 0) {
        PLOG(ERROR) << "SPI_IOC_MESSAGE(" << len << ") failed";
        return false;
    }
    return true;
}

bool FpcSensor::hwResetLocked() {
    if (!setGpioLocked(rstFd_.get(), 1)) return false;
    usleep(10000);
    if (!setGpioLocked(rstFd_.get(), 0)) return false;
    usleep(10000);
    if (!setGpioLocked(rstFd_.get(), 1)) return false;
    usleep(20000);
    return true;
}

bool FpcSensor::writeAdcLocked(uint8_t shift, uint8_t gain) {
    const uint8_t txPxl[3] = {kRegPxlCtrl, 0x0F, kDefaultPxlCtrl};
    uint8_t rxPxl[3] = {};
    if (!spiTransferLocked(txPxl, rxPxl, sizeof(txPxl))) {
        return false;
    }
    const uint8_t txAdc[3] = {kRegAdcShiftGain, shift, gain};
    uint8_t rxAdc[3] = {};
    return spiTransferLocked(txAdc, rxAdc, sizeof(txAdc));
}

bool FpcSensor::queryFingerPresentLocked(uint16_t* outMask) {
    const uint8_t txClr[2] = {kRegReadClrIrq, 0x00};
    uint8_t rxClr[2] = {};
    const uint8_t txQry[1] = {kCmdFingerQuery};
    uint8_t rxQry[1] = {};
    const uint8_t txSt[3] = {kRegFngrPresent, 0x00, 0x00};
    uint8_t rxSt[3] = {};

    spiTransferLocked(txClr, rxClr, sizeof(txClr));
    if (!spiTransferLocked(txQry, rxQry, sizeof(txQry))) {
        return false;
    }

    for (int i = 0; i < 40; i++) {
        if (getGpioLocked(irqFd_.get()) > 0) {
            break;
        }
        usleep(1000);
    }

    spiTransferLocked(txClr, rxClr, sizeof(txClr));
    if (!spiTransferLocked(txSt, rxSt, sizeof(txSt))) {
        return false;
    }

    if (outMask) {
        *outMask = (static_cast<uint16_t>(rxSt[1]) << 8) | rxSt[2];
    }
    return true;
}

bool FpcSensor::readFrameLocked(uint8_t* outPixels) {
    const uint8_t txClr[2] = {kRegReadClrIrq, 0x00};
    uint8_t rxClr[2] = {};
    const uint8_t txCap[1] = {kCmdCaptureImage};
    uint8_t rxCap[1] = {};
    std::vector<uint8_t> txImg(2 + kFpcImageSize, 0);
    std::vector<uint8_t> rxImg(2 + kFpcImageSize, 0);

    spiTransferLocked(txClr, rxClr, sizeof(txClr));
    if (!spiTransferLocked(txCap, rxCap, sizeof(txCap))) {
        return false;
    }

    for (int i = 0; i < 100; i++) {
        if (getGpioLocked(irqFd_.get()) > 0) {
            break;
        }
        usleep(1000);
    }

    spiTransferLocked(txClr, rxClr, sizeof(txClr));

    txImg[0] = kCmdReadImage;
    if (!spiTransferLocked(txImg.data(), rxImg.data(), txImg.size())) {
        return false;
    }

    std::memcpy(outPixels, rxImg.data() + 2, kFpcImageSize);
    return true;
}

bool FpcSensor::openLocked() {
    closeLocked();

    config_.spidevPath =
            ::android::base::GetProperty("vendor.fingerprint.spidev", "/dev/spidev0.0");
    config_.gpiochipPath =
            ::android::base::GetProperty("vendor.fingerprint.gpiochip", "/dev/gpiochip0");
    config_.resetGpio =
            ::android::base::GetUintProperty<uint32_t>("vendor.fingerprint.reset_gpio", 8);
    config_.irqGpio = ::android::base::GetUintProperty<uint32_t>("vendor.fingerprint.irq_gpio", 9);
    config_.spiSpeedHz =
            ::android::base::GetUintProperty<uint32_t>("vendor.fingerprint.spi_speed_hz", 5000000);

    spiFd_.reset(::open(config_.spidevPath.c_str(), O_RDWR | O_CLOEXEC));
    if (!spiFd_.ok()) {
        PLOG(ERROR) << "Failed to open " << config_.spidevPath;
        return false;
    }

    uint8_t mode = 0;
    uint8_t bpw = 8;
    uint32_t speed = config_.spiSpeedHz;
    ioctl(spiFd_.get(), SPI_IOC_WR_MODE, &mode);
    ioctl(spiFd_.get(), SPI_IOC_WR_BITS_PER_WORD, &bpw);
    ioctl(spiFd_.get(), SPI_IOC_WR_MAX_SPEED_HZ, &speed);

    chipFd_.reset(::open(config_.gpiochipPath.c_str(), O_RDONLY | O_CLOEXEC));
    if (!chipFd_.ok()) {
        PLOG(ERROR) << "Failed to open " << config_.gpiochipPath;
        closeLocked();
        return false;
    }

    if (!requestGpioLocked(config_.resetGpio, true, 1, "fpc1022_rst", &rstFd_) ||
        !requestGpioLocked(config_.irqGpio, false, 0, "fpc1022_irq", &irqFd_)) {
        closeLocked();
        return false;
    }

    const uint8_t txHwid[3] = {kRegHwid, 0x00, 0x00};
    uint8_t rxHwid[3] = {};
    if (!hwResetLocked() || !spiTransferLocked(txHwid, rxHwid, sizeof(txHwid))) {
        LOG(ERROR) << "Failed to communicate with FPC sensor";
        closeLocked();
        return false;
    }

    hwid_ = (static_cast<uint16_t>(rxHwid[1]) << 8) | rxHwid[2];
    LOG(INFO) << "FPC1022/1035 SPI sensor HWID: 0x" << std::hex << hwid_ << std::dec << " ("
              << config_.spidevPath << ")";

    if ((hwid_ & 0xFF00) != 0x0100 && (hwid_ & 0xFF00) != 0x0200) {
        LOG(ERROR) << "Unexpected FPC HWID: 0x" << std::hex << hwid_ << std::dec;
        closeLocked();
        return false;
    }

    writeAdcLocked(kDefaultShift, kDefaultGain);
    return true;
}

bool FpcSensor::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!spiFd_.ok() || !rstFd_.ok()) {
        return false;
    }
    return hwResetLocked() && writeAdcLocked(kDefaultShift, kDefaultGain);
}

bool FpcSensor::waitForFinger(bool present, const std::atomic<bool>& cancel, bool* ioError) {
    if (ioError) {
        *ioError = false;
    }

    int consecutiveErrors = 0;
    while (!cancel.load()) {
        uint16_t mask = 0;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!spiFd_.ok() || !irqFd_.ok()) {
                if (ioError) {
                    *ioError = true;
                }
                return false;
            }
            ok = queryFingerPresentLocked(&mask);
        }

        if (!ok) {
            if (++consecutiveErrors >= 5) {
                if (ioError) {
                    *ioError = true;
                }
                return false;
            }
        } else {
            consecutiveErrors = 0;
            int count = __builtin_popcount(mask);
            if (present && count >= kFingerOnPopcount) {
                return true;
            }
            if (!present && count <= kFingerOffPopcount) {
                return true;
            }
        }

        sleepInterruptibleMs(kFingerPollIntervalMs, cancel);
    }

    return false;
}

void FpcSensor::computeStats(const uint8_t* pixels, uint8_t* outMin, uint8_t* outMax,
                             double* outAvg, double* outStd) {
    uint8_t mn = 255;
    uint8_t mx = 0;
    double sum = 0.0;
    for (size_t i = 0; i < kFpcImageSize; i++) {
        uint8_t p = pixels[i];
        mn = std::min(mn, p);
        mx = std::max(mx, p);
        sum += p;
    }

    double avg = sum / static_cast<double>(kFpcImageSize);
    double sq = 0.0;
    for (size_t i = 0; i < kFpcImageSize; i++) {
        double d = static_cast<double>(pixels[i]) - avg;
        sq += d * d;
    }

    *outMin = mn;
    *outMax = mx;
    *outAvg = avg;
    *outStd = std::sqrt(sq / static_cast<double>(kFpcImageSize));
}

void FpcSensor::buildNormalizedImage(const uint8_t* raw, std::vector<uint8_t>* outScaled) {
    uint8_t mn = 0;
    uint8_t mx = 0;
    double avg = 0.0;
    double stddev = 0.0;
    computeStats(raw, &mn, &mx, &avg, &stddev);
    double span = (mx > mn) ? static_cast<double>(mx - mn) : 1.0;

    std::vector<double> norm(kFpcImageSize);
    for (size_t i = 0; i < kFpcImageSize; i++) {
        norm[i] = (static_cast<double>(raw[i] - mn) * 255.0) / span;
    }

    outScaled->resize(kFpcScaledImageSize);
    for (int y = 0; y < kFpcScaledHeight; y++) {
        double sy = static_cast<double>(y) * (kFpcHeight - 1) / (kFpcScaledHeight - 1);
        int y0 = static_cast<int>(sy);
        int y1 = std::min(y0 + 1, kFpcHeight - 1);
        double fy = sy - y0;

        for (int x = 0; x < kFpcScaledWidth; x++) {
            double sx = static_cast<double>(x) * (kFpcWidth - 1) / (kFpcScaledWidth - 1);
            int x0 = static_cast<int>(sx);
            int x1 = std::min(x0 + 1, kFpcWidth - 1);
            double fx = sx - x0;

            double v00 = norm[y0 * kFpcWidth + x0];
            double v10 = norm[y0 * kFpcWidth + x1];
            double v01 = norm[y1 * kFpcWidth + x0];
            double v11 = norm[y1 * kFpcWidth + x1];
            double v = (v00 * (1.0 - fx) + v10 * fx) * (1.0 - fy) +
                       (v01 * (1.0 - fx) + v11 * fx) * fy;

            int iv = std::clamp(static_cast<int>(v + 0.5), 0, 255);
            // Invert polarity to match FPI_IMAGE_COLORS_INVERTED (dark ridges on bright valleys).
            (*outScaled)[y * kFpcScaledWidth + x] = static_cast<uint8_t>(255 - iv);
        }
    }
}

CaptureStatus FpcSensor::captureImage(std::vector<uint8_t>* outScaled,
                                      const std::atomic<bool>& cancel) {
    if (cancel.load()) {
        return CaptureStatus::kCancelled;
    }

    std::vector<uint8_t> raw(kFpcImageSize);
    uint8_t mn = 0;
    uint8_t mx = 0;
    double avg = 0.0;
    double stddev = 0.0;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!spiFd_.ok()) {
            return CaptureStatus::kError;
        }

        // Always start from default ADC shift/gain so tuning never leaks across taps.
        uint8_t shift = kDefaultShift;
        uint8_t gain = kDefaultGain;
        if (!writeAdcLocked(shift, gain) || !readFrameLocked(raw.data())) {
            writeAdcLocked(kDefaultShift, kDefaultGain);
            return CaptureStatus::kError;
        }

        computeStats(raw.data(), &mn, &mx, &avg, &stddev);
        for (int tries = 0; tries < 3 && (avg < 50.0 || avg > 205.0) && !cancel.load(); tries++) {
            if (avg < 50.0 && shift > 1) {
                shift--;
            } else if (avg > 205.0 && shift < 14) {
                shift++;
            } else {
                break;
            }

            if (!writeAdcLocked(shift, gain) || !readFrameLocked(raw.data())) {
                break;
            }
            computeStats(raw.data(), &mn, &mx, &avg, &stddev);
        }

        writeAdcLocked(kDefaultShift, kDefaultGain);
    }

    if (cancel.load()) {
        return CaptureStatus::kCancelled;
    }
    if (stddev < kTouchStdOff) {
        return CaptureStatus::kInsufficient;
    }

    buildNormalizedImage(raw.data(), outScaled);
    return CaptureStatus::kOk;
}

}  // namespace aidl::android::hardware::biometrics::fingerprint
