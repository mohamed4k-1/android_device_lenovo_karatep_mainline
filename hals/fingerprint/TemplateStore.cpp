/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "TemplateStore.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <random>

namespace aidl::android::hardware::biometrics::fingerprint {
namespace {

constexpr uint8_t kMagic[4] = {'K', 'F', 'P', '1'};
constexpr uint32_t kFormatVersion = 1;

uint64_t randomNonZeroId() {
    std::random_device rd;
    uint64_t val = 0;
    while (val == 0) {
        val = (static_cast<uint64_t>(rd()) << 32) | static_cast<uint64_t>(rd());
    }
    return val;
}

bool writeAll(int fd, const void* buf, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    size_t written = 0;
    while (written < len) {
        ssize_t n = ::write(fd, p + written, len - written);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        written += static_cast<size_t>(n);
    }
    return true;
}

bool readAll(int fd, void* buf, size_t len) {
    uint8_t* p = static_cast<uint8_t*>(buf);
    size_t total = 0;
    while (total < len) {
        ssize_t n = ::read(fd, p + total, len - total);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        total += static_cast<size_t>(n);
    }
    return true;
}

}  // namespace

TemplateStore::TemplateStore(std::string storageDir) : storageDir_(std::move(storageDir)) {}

std::string TemplateStore::filePath() const {
    return storageDir_ + "/templates.bin";
}

bool TemplateStore::ensureDirLocked() const {
    struct stat st {};
    if (stat(storageDir_.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
        return true;
    }
    return mkdir(storageDir_.c_str(), 0700) == 0 || errno == EEXIST;
}

bool TemplateStore::load() {
    std::lock_guard<std::mutex> lock(mutex_);
    enrollments_.clear();
    nextEnrollmentId_ = 1;

    int fd = ::open(filePath().c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        authenticatorId_ = randomNonZeroId();
        return errno == ENOENT;
    }

    uint8_t magic[4] = {};
    uint32_t version = 0;
    uint64_t authId = 0;
    int32_t nextId = 1;
    uint32_t count = 0;

    bool ok = readAll(fd, magic, sizeof(magic)) &&
              std::memcmp(magic, kMagic, sizeof(kMagic)) == 0 &&
              readAll(fd, &version, sizeof(version)) && version == kFormatVersion &&
              readAll(fd, &authId, sizeof(authId)) && readAll(fd, &nextId, sizeof(nextId)) &&
              readAll(fd, &count, sizeof(count)) && count <= 64;

    if (ok) {
        authenticatorId_ = authId ? authId : randomNonZeroId();
        nextEnrollmentId_ = std::max(nextId, 1);
        enrollments_.reserve(count);

        for (uint32_t i = 0; i < count && ok; i++) {
            Enrollment e;
            uint32_t stageCount = 0;
            ok = readAll(fd, &e.id, sizeof(e.id)) &&
                 readAll(fd, &stageCount, sizeof(stageCount)) && stageCount <= 32;
            if (!ok) break;

            e.stages.reserve(stageCount);
            for (uint32_t s = 0; s < stageCount && ok; s++) {
                FeatureTemplate t;
                uint32_t pointCount = 0;
                ok = readAll(fd, &pointCount, sizeof(pointCount)) && pointCount <= 1024;
                if (!ok) break;
                t.points.resize(pointCount);
                if (pointCount > 0) {
                    ok = readAll(fd, t.points.data(), pointCount * sizeof(FeaturePoint));
                }
                e.stages.push_back(std::move(t));
            }
            if (ok) {
                nextEnrollmentId_ = std::max(nextEnrollmentId_, e.id + 1);
                enrollments_.push_back(std::move(e));
            }
        }
    }

    ::close(fd);
    if (!ok) {
        enrollments_.clear();
        authenticatorId_ = randomNonZeroId();
        nextEnrollmentId_ = 1;
        return false;
    }
    return true;
}

bool TemplateStore::saveLocked() {
    if (!ensureDirLocked()) {
        return false;
    }

    std::string path = filePath();
    std::string tmpPath = path + ".tmp";
    int fd = ::open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        return false;
    }

    uint32_t version = kFormatVersion;
    uint32_t count = static_cast<uint32_t>(enrollments_.size());
    bool ok = writeAll(fd, kMagic, sizeof(kMagic)) && writeAll(fd, &version, sizeof(version)) &&
              writeAll(fd, &authenticatorId_, sizeof(authenticatorId_)) &&
              writeAll(fd, &nextEnrollmentId_, sizeof(nextEnrollmentId_)) &&
              writeAll(fd, &count, sizeof(count));

    for (const auto& e : enrollments_) {
        if (!ok) break;
        uint32_t stageCount = static_cast<uint32_t>(e.stages.size());
        ok = writeAll(fd, &e.id, sizeof(e.id)) && writeAll(fd, &stageCount, sizeof(stageCount));
        for (const auto& s : e.stages) {
            if (!ok) break;
            uint32_t pointCount = static_cast<uint32_t>(s.points.size());
            ok = writeAll(fd, &pointCount, sizeof(pointCount));
            if (ok && pointCount > 0) {
                ok = writeAll(fd, s.points.data(), pointCount * sizeof(FeaturePoint));
            }
        }
    }

    if (ok) {
        ok = (::fsync(fd) == 0);
    }
    ::close(fd);

    if (!ok) {
        ::unlink(tmpPath.c_str());
        return false;
    }
    return ::rename(tmpPath.c_str(), path.c_str()) == 0;
}

int32_t TemplateStore::addEnrollment(std::vector<FeatureTemplate> stages) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (authenticatorId_ == 0) {
        authenticatorId_ = randomNonZeroId();
    }
    Enrollment e;
    e.id = nextEnrollmentId_++;
    e.stages = std::move(stages);
    enrollments_.push_back(std::move(e));
    if (!saveLocked()) {
        enrollments_.pop_back();
        return -1;
    }
    return enrollments_.back().id;
}

std::vector<int32_t> TemplateStore::enumerateIds() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<int32_t> ids;
    ids.reserve(enrollments_.size());
    for (const auto& e : enrollments_) {
        ids.push_back(e.id);
    }
    return ids;
}

std::vector<int32_t> TemplateStore::removeEnrollments(const std::vector<int32_t>& ids) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<int32_t> removed;
    auto it = std::remove_if(enrollments_.begin(), enrollments_.end(), [&](const Enrollment& e) {
        if (std::find(ids.begin(), ids.end(), e.id) != ids.end()) {
            removed.push_back(e.id);
            return true;
        }
        return false;
    });
    if (it != enrollments_.end()) {
        enrollments_.erase(it, enrollments_.end());
        saveLocked();
    }
    return removed;
}

int32_t TemplateStore::matchBest(const FeatureTemplate& probe, int threshold, int* outScore) const {
    std::lock_guard<std::mutex> lock(mutex_);
    int bestScore = 0;
    int32_t bestId = 0;
    for (const auto& e : enrollments_) {
        for (const auto& stage : e.stages) {
            int score = matchScore(probe, stage);
            if (score > bestScore) {
                bestScore = score;
                bestId = e.id;
            }
        }
    }
    if (outScore) {
        *outScore = bestScore;
    }
    return (bestScore >= threshold) ? bestId : 0;
}

uint64_t TemplateStore::authenticatorId() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return authenticatorId_;
}

uint64_t TemplateStore::invalidateAuthenticatorId() {
    std::lock_guard<std::mutex> lock(mutex_);
    authenticatorId_ = randomNonZeroId();
    saveLocked();
    return authenticatorId_;
}

size_t TemplateStore::count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return enrollments_.size();
}

}  // namespace aidl::android::hardware::biometrics::fingerprint
