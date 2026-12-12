#pragma once

#include "sync_policies.hpp"

namespace gciv::policy {

// Only a new local rise above a stable host baseline can start a shared chase.
// A falling host level must never bounce back from the partner's old stars.
class WantedPolicy {
public:
    enum class Action { Ignore, Clear, Match, RequestRise };
    Action Observe(uint32_t stamp, uint8_t host, uint32_t local, bool suppressed) {
        if (host > 6 || local > 6 || (seen_ && TimeDiffMs(stamp, stamp_) <= 0))
            return Action::Ignore;
        const bool rise = seen_ && host == previousHost_ && local > host &&
                          local > previousLocal_ && !suppressed;
        seen_ = true;
        stamp_ = stamp;
        previousHost_ = host;
        previousLocal_ = local;
        if (rise) return Action::RequestRise;
        if (host == local || (host && suppressed)) return Action::Ignore;
        return host ? Action::Match : Action::Clear;
    }

    static bool AcceptRise(uint32_t now, uint32_t stamp, uint32_t current,
                           uint8_t baseline, uint8_t requested) {
        const auto age = TimeDiffMs(now, stamp);
        return age >= 0 && age <= 1500 && current == baseline &&
               requested > current && requested <= 6;
    }
private:
    bool seen_ = false;
    uint32_t stamp_ = 0;
    uint32_t previousLocal_ = 0;
    uint8_t previousHost_ = 0;
};

} // namespace gciv::policy
