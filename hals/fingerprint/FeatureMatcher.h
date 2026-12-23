/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>
#include <vector>

namespace aidl::android::hardware::biometrics::fingerprint {

// Pure C++ oriented-BRIEF binary feature extractor and matcher for small
// capacitive fingerprint frames (224x176). Provides rotation-consistent Hamming
// matching without an OpenCV dependency.
struct FeaturePoint {
    uint16_t x = 0;
    uint16_t y = 0;
    uint8_t angleBin = 0;  // 0..31 (11.25 deg steps)
    uint8_t reserved = 0;
    uint64_t desc[4] = {};  // 256-bit rotated BRIEF descriptor
};

struct FeatureTemplate {
    std::vector<FeaturePoint> points;
};

constexpr int kDefaultMatchThreshold = 10;
constexpr size_t kMinFeaturesForEnroll = 25;

// Extracts up to 250 oriented FAST-9 + rotated BRIEF features from an 8-bit grayscale image.
FeatureTemplate extractFeatures(const uint8_t* image, int width, int height);

// Computes a rotation-consistent match score between two feature templates.
// Returns the size of the largest angularly consistent Lowe-ratio-verified match cluster.
int matchScore(const FeatureTemplate& probe, const FeatureTemplate& reference);

}  // namespace aidl::android::hardware::biometrics::fingerprint
