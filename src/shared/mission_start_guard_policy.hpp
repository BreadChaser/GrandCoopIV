#pragma once

#include <cstdint>

namespace gciv::policy {

// A connected Partner must not start story missions of his own. A reload or a short network drop
// makes him "not connected" for a moment; standing on a contact marker, his game then started the
// Host's mission a second time and crashed dressing its cutscene Niko. So the block holds on for a
// while after he was last known to be a Partner.
struct MissionStartGuard {
    static constexpr uint32_t kGraceMs = 15000;

    bool partner = false;      // he was a Partner when last connected
    uint32_t partnerMs = 0;

    void Restore(uint32_t savedMs) { partner = true; partnerMs = savedMs; }

    bool Block(uint32_t nowMs, bool connected, bool isHost) {
        if (connected) {
            partner = !isHost;
            partnerMs = nowMs;
        } else if (partner && nowMs - partnerMs >= kGraceMs) {
            partner = false;
        }
        return partner;
    }
};

} // namespace gciv::policy
