#pragma once

// Rules that keep a remote player's avatar from visibly falling over or sinking
// through the ground over and over: when to replay the sender's ragdoll, and
// when a replica that dropped below the sender's pose must be put back.

#include "sync_policies.hpp"

#include <cstdint>

namespace gciv::policy {

struct RemoteFallPolicy {
    // The sender's ragdoll flag must persist this long before it is replayed (a one-sample
    // blip from a bump is not a fall).
    static constexpr uint32_t kMinFlagMs   = 120;
    // One replayed fall lasts at most this long even if the flag stays set.
    static constexpr uint32_t kMaxReplayMs = 2500;
    // Gap between two replayed falls.
    static constexpr uint32_t kCooldownMs  = 1500;
    // A replica this far below the sender's pose has fallen through the ground.
    static constexpr float    kSunkBelowM  = 1.2f;
    // Collision relax is off for this long after a replica was found sunk.
    static constexpr uint32_t kRelaxBlockMs = 1500;
    // Unwanted local Euphoria ragdoll (spawn overlap, passing traffic) when the sender is
    // standing/walking normally: wait briefly, then stand the replica back up (rate-limited).
    static constexpr uint32_t kUnwantedRagdollRecoverMs  = 450;
    static constexpr uint32_t kUnwantedRagdollCooldownMs = 1200;

    struct UnwantedRagdoll {
        uint32_t sinceMs   = 0;
        uint32_t lastFixMs = 0;

        void Reset() { *this = {}; }

        bool Update(bool pedRagdoll, bool allowRagdoll, uint32_t nowMs) {
            if (!pedRagdoll || allowRagdoll) {
                sinceMs = 0;
                return false;
            }
            if (sinceMs == 0) sinceMs = nowMs ? nowMs : 1u;
            if (TimeDiffMs(nowMs, sinceMs) < static_cast<int32_t>(kUnwantedRagdollRecoverMs)) return false;
            if (lastFixMs != 0 && TimeDiffMs(nowMs, lastFixMs) < static_cast<int32_t>(kUnwantedRagdollCooldownMs)) return false;
            lastFixMs = nowMs ? nowMs : 1u;
            sinceMs   = 0;
            return true;
        }
    };

    // Replays the sender's PF_RAGDOLL/PF_DEAD state: bounded, debounced, rate-limited.
    struct RagdollGate {
        uint32_t flagSinceMs = 0;
        uint32_t startMs     = 0;
        uint32_t endMs       = 0;
        bool     active      = false;
        bool     latched     = false; // replay hit the cap; wait for the flag to drop

        void Reset() { *this = {}; }

        // True while the replica should be held in ragdoll. A dead sender is held for good.
        bool Update(bool dead, bool flagged, uint32_t nowMs) {
            if (dead) {
                if (!active) startMs = nowMs;
                active  = true;
                latched = false;
                return true;
            }
            if (!flagged) {
                flagSinceMs = 0;
                latched     = false;
                if (active) {
                    active = false;
                    endMs  = nowMs ? nowMs : 1u;
                }
                return false;
            }
            if (flagSinceMs == 0) flagSinceMs = nowMs ? nowMs : 1u;
            if (!active) {
                if (latched || TimeDiffMs(nowMs, flagSinceMs) < static_cast<int32_t>(kMinFlagMs)) return false;
                if (endMs != 0 && TimeDiffMs(nowMs, endMs) < static_cast<int32_t>(kCooldownMs)) return false;
                active  = true;
                startMs = nowMs;
                return true;
            }
            if (TimeDiffMs(nowMs, startMs) >= static_cast<int32_t>(kMaxReplayMs)) {
                active  = false;
                latched = true;
                endMs   = nowMs ? nowMs : 1u;
                return false;
            }
            return true;
        }
    };

    static bool IsSunk(float curZ, float targetZ) {
        return WireSanitizer::IsFinite(curZ) && WireSanitizer::IsFinite(targetZ) &&
               curZ < targetZ - kSunkBelowM;
    }

    static bool RelaxBlocked(uint32_t blockedUntilMs, uint32_t nowMs) {
        return blockedUntilMs != 0 && TimeDiffMs(nowMs, blockedUntilMs) < 0;
    }
};

} // namespace gciv::policy
