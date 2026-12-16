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

struct RemoteAvatarStreamingPolicy {
    // Wine can report more free 32-bit address space than the game can use.
    static constexpr uint32_t kSafeHostVirtualMB = 1450u;
    // Streaming the Partner's own character during a mission needs more headroom. Below this
    // the Host shows a light stand-in ped until the mission ends (live: the Partner looked like
    // a businessman for whole missions, because the model was never resident).
    static constexpr uint32_t kMissionStreamVirtualMB = 1900u;

    static bool CanUseExactHostAvatar(bool missionActive, bool multiplayerModelResident,
                                      uint32_t availableVirtualMB) {
        if (availableVirtualMB < kSafeHostVirtualMB) return false;
        return !missionActive || multiplayerModelResident || availableVirtualMB >= kMissionStreamVirtualMB;
    }
};

// Pure portable gameplay safety guards preventing CDrawPlayerDC NULL variation crashes
// (0x008DBF46) and mid-cutscene entity fights when a client joins on a black screen,
// loading transition, or local SP cutscene (e.g. opening "intro" on a fresh game).
struct LocalGameplaySafetyPolicy {
    static bool CanSwapLocalPlayerModel(bool pedExists,
                                        bool pedDead,
                                        bool inCar,
                                        bool cutsceneActive,
                                        bool loadscreenShown,
                                        bool screenFadedIn,
                                        bool playerControlOn) {
        return pedExists && !pedDead && !inCar &&
               !cutsceneActive && !loadscreenShown &&
               screenFadedIn && playerControlOn;
    }

    static bool ShouldPausePartnerWorldSync(bool cutsceneActive,
                                            bool screenFadedIn,
                                            bool fadeRegroupActive) {
        return cutsceneActive || (!screenFadedIn && !fadeRegroupActive);
    }

    // GTA IV's CPedPool::GetAt / CVehiclePool::GetAt has no bounds check on (handle >> 8):
    // GET_CHAR_IN_CAR_PASSENGER_SEAT on an empty seat passes NULL to GetIndex(0), producing a
    // negative wrapped handle (e.g. 0xFEE13299) that tricks DOES_CHAR_EXIST into returning true
    // and then crashes GET_CHAR_COORDINATES at 0x00BA600F. Reject out-of-bounds handles upfront.
    static bool IsPoolHandleInBounds(int32_t handle, int32_t poolCount) {
        if (handle <= 0 || poolCount <= 0 || poolCount > 4096) return false;
        const int32_t idx = handle >> 8;
        if (idx < 0 || idx >= poolCount) return false;
        const uint8_t low = static_cast<uint8_t>(handle & 0xFF);
        return (low & 0x80u) == 0u;
    }

    static bool PoolHandleGenerationMatches(int32_t handle, uint8_t slotFlag) {
        return (slotFlag & 0x80u) == 0u && slotFlag == static_cast<uint8_t>(handle & 0xFF);
    }
};

} // namespace policy
} // namespace gciv
