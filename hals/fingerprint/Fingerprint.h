/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <aidl/android/hardware/biometrics/fingerprint/BnFingerprint.h>

#include "FpcSensor.h"

#include <memory>
#include <mutex>

namespace aidl::android::hardware::biometrics::fingerprint {

namespace common = aidl::android::hardware::biometrics::common;

class Session;

class Fingerprint : public BnFingerprint {
  public:
    Fingerprint();
    ~Fingerprint() override = default;

    bool initSensor();

    ndk::ScopedAStatus getSensorProps(std::vector<SensorProps>* out) override;

    ndk::ScopedAStatus createSession(int32_t sensorId, int32_t userId,
                                     const std::shared_ptr<ISessionCallback>& cb,
                                     std::shared_ptr<ISession>* out) override;

  private:
    FpcSensor sensor_;
    std::mutex sessionMutex_;
    std::shared_ptr<Session> session_;
};

}  // namespace aidl::android::hardware::biometrics::fingerprint
