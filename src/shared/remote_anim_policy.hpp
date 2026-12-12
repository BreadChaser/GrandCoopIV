#pragma once

#include "sync_policies.hpp"

namespace gciv::policy {

inline bool ShouldRemotePedDuck(uint32_t playerFlags) {
    return (playerFlags & (PF_DUCKING | PF_IN_COVER)) != 0;
}


// ---------------------------------------------------------------------------
// RemoteAnimPolicy: decides when a remote ped may play a smooth enter/exit car
// animation instead of an instant teleport, and when a rising climb edge should
// replay. Keeps remote avatars fluid without ever warping a moving car.
// ---------------------------------------------------------------------------
struct RemoteAnimPolicy {
    static constexpr float    kSmoothEnterMaxDistM = 5.0f;
    static constexpr float    kSmoothCarMaxSpeedMps = 2.0f;
    static constexpr uint32_t kEnterTimeoutMs      = 1800u;
    static constexpr uint32_t kExitTimeoutMs       = 1400u;

    static bool ShouldResetPlayerPose(const PlayerStatePayload& prev, const PlayerStatePayload& next,
                                      float teleportSnapDist) {
        const bool respawned = (prev.flags & PF_DEAD) != 0 && (next.flags & PF_DEAD) == 0;
        return respawned || prev.episode != next.episode ||
               ShouldTeleportSnap(next.posX - prev.posX, next.posY - prev.posY, next.posZ - prev.posZ,
                                  teleportSnapDist);
    }

    static bool ShouldCancelCarEnter(int32_t pendingVehicle, int8_t pendingSeat,
                                     int32_t desiredVehicle, int8_t desiredSeat) {
        return pendingVehicle != 0 &&
               (pendingVehicle != desiredVehicle || pendingSeat != desiredSeat);
    }

    static bool ShouldUseSmoothCarEnter(float pedToCarDistM, float carSpeedMps,
                                        uint32_t animStartMs, uint32_t nowMs) {
        if (!(pedToCarDistM <= kSmoothEnterMaxDistM && carSpeedMps <= kSmoothCarMaxSpeedMps)) {
            return false;
        }
        return animStartMs == 0 ||
               TimeDiffMs(nowMs, animStartMs) < static_cast<int32_t>(kEnterTimeoutMs);
    }

    static bool ShouldUseSmoothCarExit(float carSpeedMps, uint32_t animStartMs, uint32_t nowMs) {
        if (!(carSpeedMps <= kSmoothCarMaxSpeedMps)) return false;
        return animStartMs == 0 ||
               TimeDiffMs(nowMs, animStartMs) < static_cast<int32_t>(kExitTimeoutMs);
    }

    static bool IsClimbing(uint32_t flags, float velZ, float horizSpeed) {
        if ((flags & PF_IN_VEHICLE) != 0) return false;
        if ((flags & PF_EXPLICIT_ANIM) != 0) return (flags & PF_CLIMBING) != 0;
        return (flags & PF_JUMPING) == 0 && velZ >= 1.3f && horizSpeed <= 2.6f;
    }

    static bool ShouldHoldRagdoll(uint32_t flags) {
        return (flags & PF_IN_VEHICLE) == 0 && (flags & (PF_DEAD | PF_RAGDOLL)) != 0;
    }

    static bool ShouldUseCoverTask(uint32_t flags, bool attacking, float speed) {
        constexpr uint32_t incompatible = PF_DEAD | PF_RAGDOLL | PF_IN_VEHICLE | PF_CLIMBING | PF_JUMPING;
        return (flags & PF_IN_COVER) != 0 && (flags & incompatible) == 0 && !attacking && speed < 1.1f;
    }

    static bool IsMeleeTarget(uint32_t flags, float distanceFromAttacker, float distanceFromLock) {
        return (flags & PF_MELEE_TARGET) != 0 && distanceFromAttacker <= 4.0f && distanceFromLock < 1.35f;
    }
};

} // namespace gciv::policy
