/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "KaratepFingerprint"

#include "Fingerprint.h"

#include "FeatureMatcher.h"
#include "Session.h"

#include <android-base/logging.h>

#include <cstdio>
#include <optional>

namespace aidl::android::hardware::biometrics::fingerprint {
namespace {

constexpr int32_t kSensorId = 0;
constexpr int32_t kMaxEnrollmentsPerUser = 5;

}  // namespace

Fingerprint::Fingerprint() = default;

bool Fingerprint::initSensor() {
    if (!sensor_.open()) {
        LOG(WARNING) << "FPC sensor not ready at startup; will retry on session open";
        return false;
    }
    return true;
}

ndk::ScopedAStatus Fingerprint::getSensorProps(std::vector<SensorProps>* out) {
    char hwVer[64];
    std::snprintf(hwVer, sizeof(hwVer), "fpc/fpc1022_spi/0x%04x", sensor_.hwid());

    common::ComponentInfo hwInfo;
    hwInfo.componentId = "fingerprintSensor";
    hwInfo.hardwareVersion = hwVer;
    hwInfo.firmwareVersion = "spidev";
    hwInfo.serialNumber = "00000001";

    common::ComponentInfo swInfo;
    swInfo.componentId = "matchingAlgorithm";
    swInfo.softwareVersion = "karatep-brief/1.0";

    common::CommonProps commonProps;
    commonProps.sensorId = kSensorId;
    // Userspace matching without TEE/Keymint attestation is Class 1 (CONVENIENCE).
    commonProps.sensorStrength = common::SensorStrength::CONVENIENCE;
    commonProps.maxEnrollmentsPerUser = kMaxEnrollmentsPerUser;
    commonProps.componentInfo = {hwInfo, swInfo};

    SensorProps props;
    props.commonProps = std::move(commonProps);
    props.sensorType = FingerprintSensorType::REAR;
    props.sensorLocations = {};
    props.supportsNavigationGestures = false;
    props.supportsDetectInteraction = false;
    props.halHandlesDisplayTouches = false;
    props.halControlsIllumination = false;
    props.touchDetectionParameters = std::nullopt;

    *out = {std::move(props)};
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Fingerprint::createSession(int32_t sensorId, int32_t userId,
                                              const std::shared_ptr<ISessionCallback>& cb,
                                              std::shared_ptr<ISession>* out) {
    if (sensorId != kSensorId || userId < 0 || !cb) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }

    std::lock_guard<std::mutex> lock(sessionMutex_);
    if (session_ && !session_->isClosed()) {
        LOG(ERROR) << "Open session already exists for sensor " << sensorId;
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }

    session_ = ndk::SharedRefBase::make<Session>(sensorId, userId, cb, &sensor_);
    session_->linkToDeath(cb->asBinder().get());
    *out = session_;

    LOG(INFO) << "Created session for sensorId=" << sensorId << " userId=" << userId;
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::biometrics::fingerprint
