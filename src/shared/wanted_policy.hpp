#pragma once

#include "sync_policies.hpp"

namespace gciv::policy {

// The Host's world is authoritative: police are not synced peds, so a Partner that
// shows stars runs its own dispatch and sees cops the Host does not have. The Partner
// therefore keeps no local wanted level. Only a new local rise above a stable host
// baseline is forwarded to the Host (who then owns the chase), and is cleared locally.
class WantedPolicy {
public:
    enum class Action { Ignore, Clear, RequestRise };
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
        return local ? Action::Clear : Action::Ignore;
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
