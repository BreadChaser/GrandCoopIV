#pragma once

#include "protocol.hpp"
#include <algorithm>
#include <cstddef>

namespace gciv::policy {

struct Reinforcements {
    // Charge the mission budget on creation, never on surviving population.
    // The cap also bounds clones alive at once, and nothing is added while police chase
    // the Host (a wanted level means the combatants nearby are cops, not mission enemies).
    static constexpr size_t kMaxExtras = 10;
    static size_t Allowance(size_t originals, size_t created, size_t pool,
                            size_t alive = 0, unsigned wanted = 0) {
        if (originals < 2 || pool >= 70 || wanted || alive >= kMaxExtras) return 0;
        const size_t limit = std::min<size_t>(kMaxExtras, originals * 8 / 10);
        return created >= limit ? 0
            : std::min({limit - created, size_t{2}, 70 - pool, kMaxExtras - alive});
    }

    static bool Marked(const WorldStatePayload& world, uint32_t now, float x, float y, float z) {
        if (!world.inMission || now - world.timestampMs > 750) return false;
        for (int i = 0; i < world.blipCount && i < MAX_SYNCED_BLIPS; ++i) {
            const auto& b = world.blips[i];
            if (!b.isMission || b.color != 1 || b.sprite > 3) continue;
            const float dx = x - b.x, dy = y - b.y, dz = z - b.z;
            if (dx*dx + dy*dy + dz*dz <= 1.5f * 1.5f) return true;
        }
        return false;
    }
};

} // namespace gciv::policy
