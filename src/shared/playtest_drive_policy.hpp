#pragma once

#include <cstdint>

namespace gciv::policy {

// Playtest-only: when Ctrl+F6 autodrive should decide the Host has left the car. Entering a car
// takes a moment and the seat check flickers, so nothing counts during the grace period after
// the start and the Host must be out of the driver seat for kAbsentMs in a row.
struct PlaytestDrivePolicy {
    static constexpr uint32_t kGraceMs = 3000;
    static constexpr uint32_t kAbsentMs = 1500;
    static constexpr uint32_t kEnterTimeoutMs = 15000;

    // absentSinceMs: in/out, 0 = currently seated as the driver.
    static bool LeftCar(uint32_t startMs, uint32_t nowMs, bool seatedAsDriver, uint32_t* absentSinceMs) {
        if (seatedAsDriver || nowMs - startMs < kGraceMs) { *absentSinceMs = 0; return false; }
        if (*absentSinceMs == 0) *absentSinceMs = nowMs ? nowMs : 1u;
        return nowMs - *absentSinceMs >= kAbsentMs;
    }
};

} // namespace gciv::policy
