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
// Extra PlayerState flag bit (see car_entry_policy.hpp: no wire change, old clients ignore it).
constexpr uint32_t PF_LOW_COVER = 1u << 19;  // with PF_IN_COVER: crouched behind it

struct RemoteAnimPolicy {
    static constexpr float    kSmoothEnterMaxDistM = 5.0f;
    static constexpr float    kSmoothCarMaxSpeedMps = 2.0f;
    static constexpr uint32_t kEnterTimeoutMs      = 1800u;
    static constexpr uint32_t kExitTimeoutMs       = 1400u;

    // CE can still be lowering the player into the seat or swinging
    // his feet out when the NPC timeout expires. A moving car still
    // bypasses the animation, and the entry task itself expires at 3 s.
    static constexpr uint32_t kPlayerEnterTimeoutMs = 3000u;
    static constexpr uint32_t kPlayerExitTimeoutMs = 2400u;

    // Called after placement/correction, outside aim, melee and cover tasks.
    // A neutral pad cannot take over from a cleared script task. Restore
    // the player's idle once, without restarting it every stationary frame.
    enum class FootTask { Keep, Walk, Stand, Clear };
    static FootTask SelectFootTask(bool player, uint32_t flags, float speed, float remaining,
                                   bool corrected, bool taskEnded) {
        if (flags & (PF_JUMPING | PF_CLIMBING)) return FootTask::Keep;
        if (speed > 0.35f || remaining > 0.65f) return FootTask::Walk;
        if (flags & PF_RELOADING) return FootTask::Keep;
        if (player && (corrected || taskEnded)) return FootTask::Stand;
        return taskEnded ? FootTask::Clear : FootTask::Keep;
    }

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
                                        uint32_t animStartMs, uint32_t nowMs, bool player = false) {
        if (!(pedToCarDistM <= kSmoothEnterMaxDistM && carSpeedMps <= kSmoothCarMaxSpeedMps)) {
            return false;
        }
        return animStartMs == 0 ||
               TimeDiffMs(nowMs, animStartMs) < static_cast<int32_t>(player ? kPlayerEnterTimeoutMs : kEnterTimeoutMs);
    }

    static bool ShouldUseSmoothCarExit(float carSpeedMps, uint32_t animStartMs, uint32_t nowMs, bool player = false) {
        if (!(carSpeedMps <= kSmoothCarMaxSpeedMps)) return false;
        return animStartMs == 0 ||
               TimeDiffMs(nowMs, animStartMs) < static_cast<int32_t>(player ? kPlayerExitTimeoutMs : kExitTimeoutMs);
    }

    static bool IsClimbing(uint32_t flags, float velZ, float horizSpeed) {
        if ((flags & PF_IN_VEHICLE) != 0) return false;
        if ((flags & PF_EXPLICIT_ANIM) != 0) return (flags & PF_CLIMBING) != 0;
        return (flags & PF_JUMPING) == 0 && velZ >= 1.3f && horizSpeed <= 2.6f;
    }

    static bool HoldSeatOnly(uint32_t flags) {
        return (flags & (PF_DEAD | PF_IN_VEHICLE)) == (PF_DEAD | PF_IN_VEHICLE);
    }

    static bool ShouldHoldRagdoll(uint32_t flags) {
        return (flags & PF_IN_VEHICLE) == 0 && (flags & (PF_DEAD | PF_RAGDOLL)) != 0;
    }

    // Sender: is he crouched behind low cover, or upright against a wall? (heights above the ped centre)
    static constexpr float kLowCoverHeadM = 0.45f;
    static bool IsLowCover(float headZ, float pedZ) { return headZ - pedZ < kLowCoverHeadM; }

    static bool ShouldUseCoverTask(uint32_t flags, bool attacking, float speed) {
        constexpr uint32_t incompatible = PF_DEAD | PF_RAGDOLL | PF_IN_VEHICLE | PF_CLIMBING | PF_JUMPING;
        return (flags & PF_IN_COVER) != 0 && (flags & incompatible) == 0 && !attacking && speed < 1.1f;
    }

    static bool IsMeleeTarget(uint32_t flags, float distanceFromAttacker, float distanceFromLock) {
        return (flags & PF_MELEE_TARGET) != 0 && distanceFromAttacker <= 4.0f && distanceFromLock < 1.35f;
    }

    static bool ShouldPlayReload(uint32_t flags) {
        constexpr uint32_t blocked = PF_DEAD | PF_IN_VEHICLE | PF_IN_CUTSCENE | PF_RAGDOLL;
        return (flags & (PF_RELOADING | blocked)) == PF_RELOADING;
    }

    // WeaponInfo.xml assigns these dictionaries in GTA IV and both episodes.
    static const char* ReloadDictionary(uint32_t weapon) {
        switch (weapon) {
            case 7: return "gun@handgun";
            case 9: return "gun@deagle";
            case 10: return "gun@shotgun";
            case 11: return "gun@baretta";
            case 12: return "gun@uzi";
            case 13: return "gun@mp5k";
            case 14:
            case 15: return "gun@ak47";
            case 16: return "gun@rifle";
            case 17: return "gun@m40a1";
            case 18: return "gun@rocket";
            case 21: return "gun@grnde_launch";
            case 22: return "gun@test_gun";
            case 26: return "gun@sawnoff";
            case 27: return "gun@cz75";
            case 29: return "gun@44A";
            case 30:
            case 31: return "gun@aa12";
            case 32: return "gun@p90";
            case 33: return "gun@GOLD_UZI";
            case 34: return "gun@m249";
            case 35: return "gun@DSR1";
            default: return nullptr;
        }
    }
};

} // namespace gciv::policy
