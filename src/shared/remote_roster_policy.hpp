#pragma once

#include <cstdint>

namespace gciv {
namespace policy {

// Pure portable remote-player roster lifecycle & host identity resolution.
// Guarantees the active Mission Host is NEVER erased from players_ during a
// long Host fade/loading stall (e.g. 25-30s mission load) so F11 Teleport,
// F8 Ride Along, Host blip color, and Partner HUD never lose Host identity.
struct RemoteRosterPolicy {
    static constexpr uint32_t kVisualDespawnTimeoutMs = 25000u;
    static constexpr uint32_t kNonHostEvictTimeoutMs  = 60000u;

    enum class StaleAction : uint8_t {
        Keep = 0,
        DespawnVisualsOnly,
        EvictEntry,
    };

    static int32_t WrapDiffMs(uint32_t nowMs, uint32_t thenMs) {
        return static_cast<int32_t>(nowMs - thenMs);
    }

    static bool ResolveIsHost(uint32_t playerId, uint32_t authoritativeHostId, bool currentIsHost) {
        if (playerId == 0u) return false;
        if (authoritativeHostId != 0u) return playerId == authoritativeHostId;
        return currentIsHost;
    }

    static StaleAction DecideStaleAction(bool cutsceneActive,
                                         bool hasState,
                                         bool isHost,
                                         uint32_t lastStateMs,
                                         uint32_t nowMs) {
        if (cutsceneActive || !hasState) return StaleAction::Keep;
        int32_t silentMs = WrapDiffMs(nowMs, lastStateMs);
        if (silentMs <= 0) return StaleAction::Keep;
        if (!isHost && static_cast<uint32_t>(silentMs) > kNonHostEvictTimeoutMs) {
            return StaleAction::EvictEntry;
        }
        if (static_cast<uint32_t>(silentMs) > kVisualDespawnTimeoutMs) {
            return StaleAction::DespawnVisualsOnly;
        }
        return StaleAction::Keep;
    }

    static uint32_t SelectHostPlayerId(uint32_t authoritativeHostId,
                                       bool hasAuthHostEntry,
                                       uint32_t flaggedHostId,
                                       bool localIsHost,
                                       uint32_t soleRemoteId) {
        if (localIsHost) return 0u;
        if (authoritativeHostId != 0u && hasAuthHostEntry) return authoritativeHostId;
        if (flaggedHostId != 0u) return flaggedHostId;
        if (authoritativeHostId == 0u && soleRemoteId != 0u) return soleRemoteId;
        return 0u;
    }
};

} // namespace policy
} // namespace gciv
