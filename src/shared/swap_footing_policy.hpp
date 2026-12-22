#pragma once

#include <cmath>
#include <cstdint>

namespace gciv::policy {

// A mission replaces a whole building (the garage of "Rigged to Blow" by its ruin). The new floor can lie
// higher than the old one: a player who stood inside is then stuck in it up to his waist.
struct SwapFootingPolicy {
    static constexpr uint32_t kWatchMs = 10000; // the new building takes a moment to stream in
    static constexpr float kNearM = 60.0f;
    static constexpr float kProbeAboveM = 1.0f; // above his centre: below any ceiling he can stand under
    static constexpr float kChestM = 0.4f;      // nobody stands under something this low
    static constexpr float kStepM = 0.35f;      // a kerb or a stair is no reason

    static bool Watch(uint32_t sinceMs, uint32_t nowMs, float distance) {
        return nowMs - sinceMs < kWatchMs && distance < kNearM;
    }

    // floorZ: the first floor below the probe point.
    static bool Buried(float centreZ, float floorZ) {
        const float feetZ = centreZ - 1.0f;
        return floorZ > feetZ + kStepM && floorZ <= centreZ + kChestM;
    }
};

} // namespace gciv::policy
