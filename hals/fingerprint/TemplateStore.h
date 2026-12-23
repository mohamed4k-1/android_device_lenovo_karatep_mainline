/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "FeatureMatcher.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace aidl::android::hardware::biometrics::fingerprint {

struct Enrollment {
    int32_t id = 0;
    std::vector<FeatureTemplate> stages;
};

class TemplateStore {
  public:
    explicit TemplateStore(std::string storageDir);

    bool load();
    bool saveLocked();

    int32_t addEnrollment(std::vector<FeatureTemplate> stages);
    std::vector<int32_t> enumerateIds() const;
    std::vector<int32_t> removeEnrollments(const std::vector<int32_t>& ids);
    int32_t matchBest(const FeatureTemplate& probe, int threshold, int* outScore) const;

    uint64_t authenticatorId() const;
    uint64_t invalidateAuthenticatorId();
    size_t count() const;

  private:
    bool ensureDirLocked() const;
    std::string filePath() const;

    mutable std::mutex mutex_;
    std::string storageDir_;
    uint64_t authenticatorId_ = 0;
    int32_t nextEnrollmentId_ = 1;
    std::vector<Enrollment> enrollments_;
};

}  // namespace aidl::android::hardware::biometrics::fingerprint
