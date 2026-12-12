#pragma once

#include <cstdint>

namespace gciv {
namespace policy {

// Counts only continuously observed gameplay fades. A cutscene owns the screen,
// and a long gap between ticks cannot establish that the screen stayed faded.
class MissionFadePolicy {
public:
    static constexpr uint32_t kReportAfterMs = 3500;
    static constexpr uint32_t kMaxObservationGapMs = 1000;

    bool Observe(uint32_t nowMs, bool fadedOut, bool cutsceneActive) {
        if (cutsceneActive || !fadedOut) {
            Reset();
            lastObservationMs_ = nowMs;
            return false;
        }

        if (!active_ || (nowMs - lastObservationMs_) > kMaxObservationGapMs) {
            active_ = true;
            reported_ = false;
            fadedMs_ = 0;
            lastObservationMs_ = nowMs;
            return false;
        }

        fadedMs_ += nowMs - lastObservationMs_;
        lastObservationMs_ = nowMs;
        if (!reported_ && fadedMs_ >= kReportAfterMs) {
            reported_ = true;
            return true;
        }
        return false;
    }

    uint32_t FadedMs() const { return fadedMs_; }

    void Reset() {
        active_ = false;
        reported_ = false;
        fadedMs_ = 0;
    }

private:
    uint32_t lastObservationMs_ = 0;
    uint32_t fadedMs_ = 0;
    bool active_ = false;
    bool reported_ = false;
};

} // namespace policy
} // namespace gciv
