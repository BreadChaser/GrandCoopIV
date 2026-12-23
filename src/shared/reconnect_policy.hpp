#pragma once

#include <cstdint>

namespace gciv::policy {

// When to try again after the connection was lost (not after leaving on purpose).
class Reconnect {
public:
    static constexpr uint32_t kGiveUpMs = 600000u;

    void Lost(uint32_t nowMs) {
        active_ = true;
        tries_ = 0;
        lostMs_ = lastMs_ = nowMs;
    }
    void Stop() { active_ = false; }
    bool Active() const { return active_; }

    // Ask only while nothing is connected or connecting. True: try now.
    bool Due(uint32_t nowMs) {
        if (!active_) return false;
        if (nowMs - lostMs_ >= kGiveUpMs) {
            active_ = false;
            return false;
        }
        static constexpr uint32_t waits[] = {2000u, 5000u, 10000u, 15000u};
        if (nowMs - lastMs_ < waits[tries_ < 3u ? tries_ : 3u]) return false;
        lastMs_ = nowMs;
        ++tries_;
        return true;
    }

private:
    bool active_ = false;
    uint32_t tries_ = 0, lostMs_ = 0, lastMs_ = 0;
};

} // namespace gciv::policy
