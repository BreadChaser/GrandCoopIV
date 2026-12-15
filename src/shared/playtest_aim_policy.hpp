#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gciv::policy {

// Playtest-only: which ped Ctrl+F4 shoots, and which way to face. Peds roughly in front of the
// player win; if none are in front, the nearest ped in range is used.
struct PlaytestAimPolicy {
    struct Candidate {
        int32_t handle;
        float x, y, z;
    };

    static constexpr float kMaxDist = 40.0f;
    static constexpr float kFrontDot = 0.5f; // within ~60 degrees of the facing direction

    // GTA heading (degrees, 0 = +Y, counter-clockwise) to face from (fx,fy) toward (tx,ty).
    static float HeadingTo(float fx, float fy, float tx, float ty) {
        const float rad = std::atan2(-(tx - fx), ty - fy);
        float deg = rad * 57.29577951f;
        if (deg < 0.0f) deg += 360.0f;
        return deg;
    }

    // Index of the chosen candidate, or -1 when nobody is within kMaxDist.
    static int Choose(float px, float py, float pz, float headingDeg, const std::vector<Candidate>& peds) {
        const float rad = headingDeg * 0.01745329252f;
        const float fwdX = -std::sin(rad), fwdY = std::cos(rad);
        int bestFront = -1, bestAny = -1;
        float dFront = 0.0f, dAny = 0.0f;
        for (size_t i = 0; i < peds.size(); ++i) {
            const float dx = peds[i].x - px, dy = peds[i].y - py, dz = peds[i].z - pz;
            const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d > kMaxDist) continue;
            if (bestAny < 0 || d < dAny) { bestAny = static_cast<int>(i); dAny = d; }
            const float flat = std::sqrt(dx * dx + dy * dy);
            const bool front = flat < 0.01f || (dx * fwdX + dy * fwdY) / flat >= kFrontDot;
            if (front && (bestFront < 0 || d < dFront)) { bestFront = static_cast<int>(i); dFront = d; }
        }
        return bestFront >= 0 ? bestFront : bestAny;
    }
};

} // namespace gciv::policy
