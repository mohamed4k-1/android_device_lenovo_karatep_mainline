/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "FeatureMatcher.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace aidl::android::hardware::biometrics::fingerprint {
namespace {

constexpr int kPatchRadius = 15;
constexpr int kMaxKeypoints = 250;
constexpr int kFastThreshold = 10;
constexpr int kAngleBins = 32;
constexpr int kRotationHistBins = 16;
constexpr int kNumBriefBits = 256;
constexpr int kMaxHammingDistance = 64;
constexpr float kLoweRatio = 0.78f;

constexpr double kPi = 3.14159265358979323846;

// Circle offsets (radius 3, 16 pixels) for FAST-9 corner detection.
constexpr int kFastDx[16] = {0, 1, 2, 3, 3, 3, 2, 1, 0, -1, -2, -3, -3, -3, -2, -1};
constexpr int kFastDy[16] = {-3, -3, -2, -1, 0, 1, 2, 3, 3, 3, 2, 1, 0, -1, -2, -3};

struct RawKeypoint {
    int x = 0;
    int y = 0;
    int score = 0;
};

struct BriefPair {
    int8_t x1;
    int8_t y1;
    int8_t x2;
    int8_t y2;
};

struct Tables {
    std::array<BriefPair, kNumBriefBits> pairs{};
    std::array<double, kAngleBins> cosLut{};
    std::array<double, kAngleBins> sinLut{};

    Tables() {
        // Deterministic LCG seeded for well-distributed sample pairs inside radius 12.
        uint32_t state = 0x5A3C9E17u;
        auto nextCoord = [&state]() -> int8_t {
            state = state * 1664525u + 1013904223u;
            int v = static_cast<int>((state >> 20) % 25u) - 12;
            return static_cast<int8_t>(v);
        };
        for (int i = 0; i < kNumBriefBits; i++) {
            int8_t x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            do {
                x1 = nextCoord();
                y1 = nextCoord();
                x2 = nextCoord();
                y2 = nextCoord();
            } while ((x1 == x2 && y1 == y2) || (x1 * x1 + y1 * y1 > 144) ||
                     (x2 * x2 + y2 * y2 > 144));
            pairs[i] = {x1, y1, x2, y2};
        }
        for (int b = 0; b < kAngleBins; b++) {
            double theta = (2.0 * kPi * b) / kAngleBins;
            cosLut[b] = std::cos(theta);
            sinLut[b] = std::sin(theta);
        }
    }
};

const Tables& getTables() {
    static const Tables kTables;
    return kTables;
}

// Separable 3x3 integer Gaussian blur [1 2 1] / 16 to suppress sensor shot noise.
std::vector<uint8_t> gaussianBlur3x3(const uint8_t* src, int width, int height) {
    std::vector<uint8_t> tmp(static_cast<size_t>(width) * height, 0);
    std::vector<uint8_t> dst(static_cast<size_t>(width) * height, 0);

    for (int y = 0; y < height; y++) {
        const uint8_t* row = src + y * width;
        uint8_t* out = tmp.data() + y * width;
        for (int x = 0; x < width; x++) {
            int xm = std::max(x - 1, 0);
            int xp = std::min(x + 1, width - 1);
            out[x] = static_cast<uint8_t>((row[xm] + (row[x] << 1) + row[xp] + 2) >> 2);
        }
    }
    for (int y = 0; y < height; y++) {
        int ym = std::max(y - 1, 0);
        int yp = std::min(y + 1, height - 1);
        for (int x = 0; x < width; x++) {
            int val = tmp[ym * width + x] + (tmp[y * width + x] << 1) + tmp[yp * width + x];
            dst[y * width + x] = static_cast<uint8_t>((val + 2) >> 2);
        }
    }
    return dst;
}

int fast9Score(const uint8_t* img, int width, int x, int y, int threshold) {
    int center = img[y * width + x];
    int hi = center + threshold;
    int lo = center - threshold;

    int diff[16];
    for (int i = 0; i < 16; i++) {
        diff[i] = static_cast<int>(img[(y + kFastDy[i]) * width + (x + kFastDx[i])]) - center;
    }

    // Check quick cardinal rejection first.
    int brightCardinal = (img[(y - 3) * width + x] > hi) + (img[(y + 3) * width + x] > hi) +
                         (img[y * width + x + 3] > hi) + (img[y * width + x - 3] > hi);
    int darkCardinal = (img[(y - 3) * width + x] < lo) + (img[(y + 3) * width + x] < lo) +
                       (img[y * width + x + 3] < lo) + (img[y * width + x - 3] < lo);
    if (brightCardinal < 3 && darkCardinal < 3) {
        return 0;
    }

    int bestRun = 0;
    int bestScore = 0;

    for (int sign : {1, -1}) {
        int run = 0;
        for (int i = 0; i < 16 + 8; i++) {
            int d = diff[i & 15] * sign;
            if (d > threshold) {
                if (++run >= 9) {
                    int minExcess = d;
                    for (int k = 1; k < 9; k++) {
                        int dk = diff[(i - k) & 15] * sign;
                        minExcess = std::min(minExcess, dk);
                    }
                    if (run > bestRun || minExcess > bestScore) {
                        bestRun = run;
                        bestScore = minExcess;
                    }
                }
            } else {
                run = 0;
            }
        }
    }
    return bestScore;
}

uint8_t computeAngleBin(const uint8_t* img, int width, int cx, int cy) {
    int64_t m10 = 0;
    int64_t m01 = 0;
    constexpr int kR = 11;
    for (int dy = -kR; dy <= kR; dy++) {
        int y = cy + dy;
        const uint8_t* row = img + y * width;
        for (int dx = -kR; dx <= kR; dx++) {
            if (dx * dx + dy * dy > kR * kR) {
                continue;
            }
            int intensity = row[cx + dx];
            m10 += static_cast<int64_t>(dx) * intensity;
            m01 += static_cast<int64_t>(dy) * intensity;
        }
    }
    double theta = std::atan2(static_cast<double>(m01), static_cast<double>(m10));
    if (theta < 0.0) {
        theta += 2.0 * kPi;
    }
    int bin = static_cast<int>(std::lround((theta * kAngleBins) / (2.0 * kPi))) % kAngleBins;
    return static_cast<uint8_t>(bin);
}

inline int hammingDistance(const FeaturePoint& a, const FeaturePoint& b) {
    return __builtin_popcountll(a.desc[0] ^ b.desc[0]) +
           __builtin_popcountll(a.desc[1] ^ b.desc[1]) +
           __builtin_popcountll(a.desc[2] ^ b.desc[2]) +
           __builtin_popcountll(a.desc[3] ^ b.desc[3]);
}

}  // namespace

FeatureTemplate extractFeatures(const uint8_t* image, int width, int height) {
    FeatureTemplate out;
    if (!image || width <= 2 * kPatchRadius + 2 || height <= 2 * kPatchRadius + 2) {
        return out;
    }

    const Tables& tables = getTables();
    std::vector<uint8_t> blurred = gaussianBlur3x3(image, width, height);
    std::vector<int> scores(static_cast<size_t>(width) * height, 0);

    for (int y = kPatchRadius; y < height - kPatchRadius; y++) {
        for (int x = kPatchRadius; x < width - kPatchRadius; x++) {
            scores[y * width + x] = fast9Score(blurred.data(), width, x, y, kFastThreshold);
        }
    }

    // 3x3 non-maximum suppression.
    std::vector<RawKeypoint> kps;
    kps.reserve(512);
    for (int y = kPatchRadius; y < height - kPatchRadius; y++) {
        for (int x = kPatchRadius; x < width - kPatchRadius; x++) {
            int s = scores[y * width + x];
            if (s <= 0) {
                continue;
            }
            bool isMax = true;
            for (int dy = -1; dy <= 1 && isMax; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    if (dx == 0 && dy == 0) continue;
                    if (scores[(y + dy) * width + (x + dx)] > s) {
                        isMax = false;
                        break;
                    }
                }
            }
            if (isMax) {
                kps.push_back({x, y, s});
            }
        }
    }

    std::sort(kps.begin(), kps.end(),
              [](const RawKeypoint& a, const RawKeypoint& b) { return a.score > b.score; });
    if (kps.size() > kMaxKeypoints) {
        kps.resize(kMaxKeypoints);
    }

    out.points.reserve(kps.size());
    for (const auto& kp : kps) {
        FeaturePoint fp;
        fp.x = static_cast<uint16_t>(kp.x);
        fp.y = static_cast<uint16_t>(kp.y);
        fp.angleBin = computeAngleBin(blurred.data(), width, kp.x, kp.y);

        double c = tables.cosLut[fp.angleBin];
        double s = tables.sinLut[fp.angleBin];

        for (int i = 0; i < kNumBriefBits; i++) {
            const BriefPair& p = tables.pairs[i];
            int rx1 = static_cast<int>(std::lround(c * p.x1 - s * p.y1));
            int ry1 = static_cast<int>(std::lround(s * p.x1 + c * p.y1));
            int rx2 = static_cast<int>(std::lround(c * p.x2 - s * p.y2));
            int ry2 = static_cast<int>(std::lround(s * p.x2 + c * p.y2));

            uint8_t v1 = blurred[(kp.y + ry1) * width + (kp.x + rx1)];
            uint8_t v2 = blurred[(kp.y + ry2) * width + (kp.x + rx2)];
            if (v1 < v2) {
                fp.desc[i >> 6] |= (1ULL << (i & 63));
            }
        }
        out.points.push_back(fp);
    }

    return out;
}

int matchScore(const FeatureTemplate& probe, const FeatureTemplate& reference) {
    if (probe.points.size() < 2 || reference.points.size() < 2) {
        return 0;
    }

    // Track angular delta histogram so spurious matches across unrelated fingers
    // do not accumulate into a false accept.
    std::array<int, kRotationHistBins> hist{};

    for (const auto& p : probe.points) {
        int bestDist = kNumBriefBits + 1;
        int secondDist = kNumBriefBits + 1;
        uint8_t bestRefAngle = 0;

        for (const auto& r : reference.points) {
            int d = hammingDistance(p, r);
            if (d < bestDist) {
                secondDist = bestDist;
                bestDist = d;
                bestRefAngle = r.angleBin;
            } else if (d < secondDist) {
                secondDist = d;
            }
        }

        if (bestDist <= kMaxHammingDistance &&
            static_cast<float>(bestDist) < kLoweRatio * static_cast<float>(secondDist)) {
            int diffBin = (static_cast<int>(p.angleBin) - static_cast<int>(bestRefAngle) +
                           kAngleBins) %
                          kAngleBins;
            int histBin = diffBin / (kAngleBins / kRotationHistBins);
            hist[histBin]++;
        }
    }

    // Smooth neighboring rotation bins (angle quantization boundary tolerance).
    int bestCluster = 0;
    for (int i = 0; i < kRotationHistBins; i++) {
        int prev = (i + kRotationHistBins - 1) % kRotationHistBins;
        int next = (i + 1) % kRotationHistBins;
        int cluster = hist[prev] + hist[i] + hist[next];
        bestCluster = std::max(bestCluster, cluster);
    }
    return bestCluster;
}

}  // namespace aidl::android::hardware::biometrics::fingerprint
