#pragma once

#include "protocol.hpp"

#include <algorithm>
#include <cstdint>

namespace gciv::policy {

struct PedCombatPolicy {
    static constexpr uint32_t kHitHoldMs = 1400;
    static constexpr uint32_t kRetaliationMs = 3000;
    static constexpr uint32_t kMaxDamage = 500;

    struct Hit {
        uint32_t damage = 0;
        bool lethal = false;
    };

    static Hit CaptureHit(uint32_t previousHealth, uint32_t health, bool wasDead,
                          bool dead, bool damagedByLocal) {
        if (!damagedByLocal || wasDead) return {};
        const uint32_t loss = previousHealth > health ? previousHealth - health : 0u;
        if (dead) return {std::max(1u, std::min(loss, kMaxDamage)), true};
        return {std::min(loss, kMaxDamage), false};
    }

    static uint32_t DamageOnHost(const EntityDamagePayload& hit, uint32_t hostHealth) {
        if (hit.damage <= 0) return 0;
        // Legacy clients use this bit for inferred headshots. It requests a
        // lethal hit against the original ped, whose health can differ from the replica.
        return hit.isHeadshot ? std::max(hostHealth, 200u)
                             : std::min(static_cast<uint32_t>(hit.damage), kMaxDamage);
    }

    static bool IsRecent(uint32_t stamp, uint32_t nowMs, uint32_t duration) {
        return stamp != 0 && nowMs - stamp < duration;
    }

    static bool ShouldRetaliate(uint16_t flags, uint32_t lastHitMs, uint32_t nowMs,
                                bool targetAlive, float distance) {
        constexpr uint16_t required = NPF_MISSION_PED | NPF_IN_COMBAT | NPF_SHOOTING;
        return targetAlive && (flags & required) == required && distance < 32.0f &&
               IsRecent(lastHitMs, nowMs, kRetaliationMs);
    }
};

} // namespace gciv::policy
