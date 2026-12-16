#pragma once

#include <cstdint>

namespace gciv::policy {

// Host low-health telemetry. Health does not regenerate, so a fixed-interval report repeated the
// same value for whole missions (191 identical lines in one live session). Report a new low or
// a drop, at most every 4 s; recovering above the threshold re-arms it.
struct LowHealthReportPolicy {
    static constexpr uint32_t kThreshold = 135u;
    static constexpr uint32_t kMinGapMs = 4000u;

    struct State { uint32_t lastHp = 0; uint32_t lastMs = 0; };

    static bool ShouldReport(State& s, uint32_t hp, uint32_t nowMs) {
        if (hp > kThreshold) { s = {}; return false; }
        if (s.lastMs != 0 && (hp >= s.lastHp || nowMs - s.lastMs < kMinGapMs)) return false;
        s.lastHp = hp;
        s.lastMs = nowMs ? nowMs : 1u;
        return true;
    }
};

} // namespace gciv::policy
