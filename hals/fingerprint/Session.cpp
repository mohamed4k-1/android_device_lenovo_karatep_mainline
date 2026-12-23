/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "KaratepFingerprint"

#include "Session.h"

#include "FeatureMatcher.h"

#include <aidl/android/hardware/biometrics/common/BnCancellationSignal.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android-base/stringprintf.h>
#include <android/binder_ibinder.h>

#include <random>

namespace aidl::android::hardware::biometrics::fingerprint {
namespace {

constexpr int32_t kEnrollStages = 5;
constexpr int32_t kMaxEnrollmentsPerUser = 5;
constexpr int kTimedLockoutAttempts = 5;
constexpr int kPermanentLockoutAttempts = 20;
constexpr auto kTimedLockoutDuration = std::chrono::seconds(30);

class FlagCancellationSignal : public common::BnCancellationSignal {
  public:
    explicit FlagCancellationSignal(std::shared_ptr<std::atomic<bool>> flag)
        : flag_(std::move(flag)) {}

    ndk::ScopedAStatus cancel() override {
        flag_->store(true);
        return ndk::ScopedAStatus::ok();
    }

  private:
    std::shared_ptr<std::atomic<bool>> flag_;
};

void onClientDeath(void* cookie) {
    LOG(INFO) << "Fingerprint client died; closing session";
    auto* session = static_cast<Session*>(cookie);
    if (session && !session->isClosed()) {
        session->close();
    }
}

int64_t randomChallenge() {
    std::random_device rd;
    uint64_t val = 0;
    while (val == 0) {
        val = (static_cast<uint64_t>(rd()) << 32) | static_cast<uint64_t>(rd());
    }
    return static_cast<int64_t>(val);
}

std::string userStorageDir(int32_t userId) {
    return ::android::base::StringPrintf("/data/vendor_de/%d/fpdata", userId);
}

}  // namespace

Session::Session(int32_t sensorId, int32_t userId, std::shared_ptr<ISessionCallback> cb,
                 FpcSensor* sensor)
    : sensorId_(sensorId),
      userId_(userId),
      matchThreshold_(static_cast<int>(::android::base::GetIntProperty<int32_t>(
              "vendor.fingerprint.match_threshold", kDefaultMatchThreshold, 1, 200))),
      cb_(std::move(cb)),
      sensor_(sensor),
      store_(userStorageDir(userId)),
      worker_(&Session::workerLoop, this) {
    if (!store_.load()) {
        LOG(WARNING) << "Failed to load template store for user " << userId_;
    }
    deathRecipient_ = AIBinder_DeathRecipient_new(onClientDeath);
}

Session::~Session() {
    close();
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> dlock(deathMutex_);
    if (deathRecipient_) {
        AIBinder_DeathRecipient_delete(deathRecipient_);
        deathRecipient_ = nullptr;
    }
}

void Session::linkToDeath(AIBinder* binder) {
    std::lock_guard<std::mutex> dlock(deathMutex_);
    if (deathRecipient_ && binder) {
        AIBinder_linkToDeath(binder, deathRecipient_, this);
    }
}

bool Session::isClosed() const {
    return closed_.load();
}

void Session::workerLoop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return stopWorker_ || !queue_.empty(); });
            if (stopWorker_ && queue_.empty()) {
                break;
            }
            task = std::move(queue_.front());
            queue_.pop_front();
        }
        if (task) {
            task();
        }
    }
}

void Session::enqueue(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopWorker_) {
            return;
        }
        queue_.push_back(std::move(task));
    }
    cv_.notify_one();
}

void Session::cancelActiveLocked() {
    if (activeCancel_) {
        activeCancel_->store(true);
    }
}

std::shared_ptr<common::ICancellationSignal> Session::newCancelSignal() {
    auto flag = std::make_shared<std::atomic<bool>>(false);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        activeCancel_ = flag;
    }
    return ndk::SharedRefBase::make<FlagCancellationSignal>(flag);
}

ndk::ScopedAStatus Session::generateChallenge() {
    enqueue([this] {
        int64_t challenge = randomChallenge();
        cb_->onChallengeGenerated(challenge);
    });
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::revokeChallenge(int64_t challenge) {
    enqueue([this, challenge] { cb_->onChallengeRevoked(challenge); });
    return ndk::ScopedAStatus::ok();
}

bool Session::checkAndReportLockout() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (permanentlyLocked_) {
        cb_->onLockoutPermanent();
        return true;
    }
    auto now = std::chrono::steady_clock::now();
    if (lockoutUntil_ > now) {
        auto remainingMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(lockoutUntil_ - now).count();
        cb_->onLockoutTimed(remainingMs);
        return true;
    }
    return false;
}

void Session::recordFailedAttempt() {
    int attempts = 0;
    bool permanent = false;
    bool timed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        attempts = ++failedAttempts_;
        if (attempts >= kPermanentLockoutAttempts) {
            permanentlyLocked_ = true;
            permanent = true;
        } else if (attempts % kTimedLockoutAttempts == 0) {
            lockoutUntil_ = std::chrono::steady_clock::now() + kTimedLockoutDuration;
            timed = true;
        }
    }
    if (permanent) {
        cb_->onLockoutPermanent();
    } else if (timed) {
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(kTimedLockoutDuration)
                          .count();
        cb_->onLockoutTimed(ms);
    }
}

void Session::clearLockout() {
    std::lock_guard<std::mutex> lock(mutex_);
    failedAttempts_ = 0;
    permanentlyLocked_ = false;
    lockoutUntil_ = {};
}

void Session::doEnroll(const std::shared_ptr<std::atomic<bool>>& cancel) {
    cb_->onAcquired(AcquiredInfo::START, 0);

    if (static_cast<int32_t>(store_.count()) >= kMaxEnrollmentsPerUser) {
        cb_->onError(Error::NO_SPACE, 0);
        return;
    }

    if (!sensor_->open()) {
        LOG(ERROR) << "Cannot open FPC sensor for enrollment";
        cb_->onError(Error::HW_UNAVAILABLE, 0);
        return;
    }
    sensor_->reset();

    std::vector<FeatureTemplate> stages;
    stages.reserve(kEnrollStages);

    std::vector<uint8_t> image;
    while (static_cast<int32_t>(stages.size()) < kEnrollStages) {
        if (cancel->load()) {
            cb_->onError(Error::CANCELED, 0);
            return;
        }

        bool ioError = false;
        if (!sensor_->waitForFinger(true, *cancel, &ioError)) {
            if (ioError) {
                cb_->onError(Error::HW_UNAVAILABLE, 0);
            } else {
                cb_->onError(Error::CANCELED, 0);
            }
            return;
        }

        CaptureStatus status = sensor_->captureImage(&image, *cancel);
        if (status == CaptureStatus::kCancelled) {
            cb_->onError(Error::CANCELED, 0);
            return;
        }
        if (status == CaptureStatus::kError) {
            cb_->onError(Error::HW_UNAVAILABLE, 0);
            return;
        }
        if (status == CaptureStatus::kInsufficient) {
            cb_->onAcquired(AcquiredInfo::TOO_FAST, 0);
            sensor_->waitForFinger(false, *cancel);
            continue;
        }

        FeatureTemplate tmpl = extractFeatures(image.data(), kFpcScaledWidth, kFpcScaledHeight);
        if (tmpl.points.size() < kMinFeaturesForEnroll) {
            LOG(INFO) << "Enroll frame rejected: only " << tmpl.points.size() << " features";
            cb_->onAcquired(AcquiredInfo::INSUFFICIENT, 0);
            sensor_->waitForFinger(false, *cancel);
            continue;
        }

        stages.push_back(std::move(tmpl));
        int32_t remaining = kEnrollStages - static_cast<int32_t>(stages.size());
        cb_->onAcquired(AcquiredInfo::GOOD, 0);

        if (remaining == 0) {
            int32_t id = store_.addEnrollment(std::move(stages));
            if (id <= 0) {
                LOG(ERROR) << "Failed to persist enrolled template for user " << userId_;
                cb_->onError(Error::UNABLE_TO_PROCESS, 0);
                return;
            }
            LOG(INFO) << "Enrolled fingerprint id=" << id << " for user " << userId_;
            cb_->onEnrollmentProgress(id, 0);
            return;
        }

        // Report progress with placeholder id 0 until final stage persists the template.
        cb_->onEnrollmentProgress(0, remaining);
        sensor_->waitForFinger(false, *cancel);
    }
}

void Session::doAuthenticate(const std::shared_ptr<std::atomic<bool>>& cancel) {
    cb_->onAcquired(AcquiredInfo::START, 0);

    if (checkAndReportLockout()) {
        return;
    }

    if (!sensor_->open()) {
        LOG(ERROR) << "Cannot open FPC sensor for authentication";
        cb_->onError(Error::HW_UNAVAILABLE, 0);
        return;
    }
    sensor_->reset();

    std::vector<uint8_t> image;
    while (!cancel->load()) {
        bool ioError = false;
        if (!sensor_->waitForFinger(true, *cancel, &ioError)) {
            if (ioError) {
                cb_->onError(Error::HW_UNAVAILABLE, 0);
            } else {
                cb_->onError(Error::CANCELED, 0);
            }
            return;
        }

        CaptureStatus status = sensor_->captureImage(&image, *cancel);
        if (status == CaptureStatus::kCancelled) {
            cb_->onError(Error::CANCELED, 0);
            return;
        }
        if (status == CaptureStatus::kError) {
            cb_->onError(Error::HW_UNAVAILABLE, 0);
            return;
        }
        if (status == CaptureStatus::kInsufficient) {
            cb_->onAcquired(AcquiredInfo::TOO_FAST, 0);
            sensor_->waitForFinger(false, *cancel);
            continue;
        }

        FeatureTemplate probe = extractFeatures(image.data(), kFpcScaledWidth, kFpcScaledHeight);
        int score = 0;
        int32_t matchedId = store_.matchBest(probe, matchThreshold_, &score);
        LOG(INFO) << "Auth match score=" << score << " threshold=" << matchThreshold_
                  << " features=" << probe.points.size() << " matchedId=" << matchedId;

        if (matchedId > 0) {
            clearLockout();
            cb_->onAcquired(AcquiredInfo::GOOD, 0);
            // CONVENIENCE (Class 1) sensors must not forge a TEE-signed HardwareAuthToken.
            keymaster::HardwareAuthToken emptyHat;
            cb_->onAuthenticationSucceeded(matchedId, emptyHat);
            return;
        }

        cb_->onAuthenticationFailed();
        recordFailedAttempt();
        if (checkAndReportLockout()) {
            return;
        }

        sensor_->waitForFinger(false, *cancel);
    }

    cb_->onError(Error::CANCELED, 0);
}

ndk::ScopedAStatus Session::enroll(const keymaster::HardwareAuthToken& /*hat*/,
                                   std::shared_ptr<common::ICancellationSignal>* out) {
    auto signal = newCancelSignal();
    std::shared_ptr<std::atomic<bool>> flag;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        flag = activeCancel_;
    }
    enqueue([this, flag] { doEnroll(flag); });
    *out = std::move(signal);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::authenticate(int64_t /*operationId*/,
                                         std::shared_ptr<common::ICancellationSignal>* out) {
    auto signal = newCancelSignal();
    std::shared_ptr<std::atomic<bool>> flag;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        flag = activeCancel_;
    }
    enqueue([this, flag] { doAuthenticate(flag); });
    *out = std::move(signal);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::detectInteraction(std::shared_ptr<common::ICancellationSignal>* out) {
    auto signal = newCancelSignal();
    enqueue([this] { cb_->onError(Error::UNABLE_TO_PROCESS, 0); });
    *out = std::move(signal);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::enumerateEnrollments() {
    enqueue([this] { cb_->onEnrollmentsEnumerated(store_.enumerateIds()); });
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::removeEnrollments(const std::vector<int32_t>& enrollmentIds) {
    enqueue([this, enrollmentIds] {
        auto removed = store_.removeEnrollments(enrollmentIds);
        cb_->onEnrollmentsRemoved(removed);
    });
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::getAuthenticatorId() {
    enqueue([this] { cb_->onAuthenticatorIdRetrieved(static_cast<int64_t>(store_.authenticatorId())); });
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::invalidateAuthenticatorId() {
    enqueue([this] {
        uint64_t newId = store_.invalidateAuthenticatorId();
        cb_->onAuthenticatorIdInvalidated(static_cast<int64_t>(newId));
    });
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::resetLockout(const keymaster::HardwareAuthToken& /*hat*/) {
    enqueue([this] {
        clearLockout();
        cb_->onLockoutCleared();
    });
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::close() {
    bool expected = false;
    if (!closed_.compare_exchange_strong(expected, true)) {
        return ndk::ScopedAStatus::ok();
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        cancelActiveLocked();
        stopWorker_ = true;
    }
    cv_.notify_all();

    if (worker_.joinable() && std::this_thread::get_id() != worker_.get_id()) {
        worker_.join();
    }
    cb_->onSessionClosed();
    LOG(INFO) << "Closed session for sensorId=" << sensorId_ << " userId=" << userId_;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onPointerDown(int32_t /*pointerId*/, int32_t /*x*/, int32_t /*y*/,
                                          float /*minor*/, float /*major*/) {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onPointerUp(int32_t /*pointerId*/) {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onUiReady() {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::authenticateWithContext(
        int64_t operationId, const common::OperationContext& /*context*/,
        std::shared_ptr<common::ICancellationSignal>* out) {
    return authenticate(operationId, out);
}

ndk::ScopedAStatus Session::enrollWithContext(const keymaster::HardwareAuthToken& hat,
                                              const common::OperationContext& /*context*/,
                                              std::shared_ptr<common::ICancellationSignal>* out) {
    return enroll(hat, out);
}

ndk::ScopedAStatus Session::detectInteractionWithContext(
        const common::OperationContext& /*context*/,
        std::shared_ptr<common::ICancellationSignal>* out) {
    return detectInteraction(out);
}

ndk::ScopedAStatus Session::onPointerDownWithContext(const PointerContext& /*context*/) {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onPointerUpWithContext(const PointerContext& /*context*/) {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onContextChanged(const common::OperationContext& /*context*/) {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onPointerCancelWithContext(const PointerContext& /*context*/) {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::setIgnoreDisplayTouches(bool /*shouldIgnore*/) {
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::biometrics::fingerprint
