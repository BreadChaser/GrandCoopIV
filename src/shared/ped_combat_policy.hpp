#pragma once

#include "protocol.hpp"

#include <algorithm>
#include <cstdint>

namespace gciv::policy {

// Replay a host knockdown once. A local impact may already have started it.
struct PedKnockdown {
    bool active = false;

    bool Observe(uint16_t flags, uint32_t ageMs, bool alreadyFalling) {
        const bool falling = (flags & NPF_RAGDOLL) && !(flags & (NPF_DEAD | NPF_IN_VEHICLE));
        const bool start = falling && !active && !alreadyFalling && ageMs <= 350u;
        active = falling;
        return start;
    }
};

struct PedCombatPolicy {
    static constexpr uint32_t kHitHoldMs = 1400;
    static constexpr uint32_t kRetaliationMs = 3000;
    static constexpr uint32_t kMaxDamage = 500;

    struct Hit {
        uint32_t damage = 0;
        bool lethal = false;
    };

    // CaptureHit has just sampled this replica. Advance its baseline along with
    // the scripted injury so the next frame cannot echo that loss to the host.
    static bool ReconcileLivingHealth(int hostHp, uint32_t holdUntil, uint32_t now,
                                      uint32_t& sampledHp) {
        if (hostHp <= 0 || hostHp > 1000 ||
            (holdUntil && static_cast<int32_t>(now - holdUntil) < 0)) return false;
        const auto target = static_cast<uint32_t>(hostHp);
        if (sampledHp == target) return false;
        sampledHp = target;
        return true;
    }

    static Hit CaptureHit(uint32_t previousHealth, uint32_t health, bool wasDead,
                          bool dead, bool damagedByLocal) {
        if (!damagedByLocal || wasDead) return {};
        const uint32_t loss = previousHealth > health ? previousHealth - health : 0u;
        if (dead) return {std::max(1u, std::min(loss, kMaxDamage)), true};
        return {std::min(loss, kMaxDamage), false};
    }

    // IsCharDead can lag the health drop by a frame, so the hit that killed a replica
    // is first captured as non-lethal. When the replica then reads dead shortly after
    // our own hit and no lethal hit was sent, the kill must still reach the Host.
    static constexpr uint32_t kKillFollowMs = 1000;
    static bool ShouldEscalateKill(bool dead, uint32_t lastLocalHitMs, uint32_t lethalHitMs,
                                   uint32_t nowMs) {
        return dead && IsRecent(lastLocalHitMs, nowMs, kKillFollowMs) &&
               !IsRecent(lethalHitMs, nowMs, kKillFollowMs);
    }

    // What the Host does with a Partner hit on an original ped. Everything but Apply is a dropped
    // hit and is logged with the reason (telemetry) so a lost kill is never silent.
    enum class HostHit { Apply, Ignore, NotMapped, Gone, AlreadyDead };
    static HostHit ClassifyHostHit(bool cutsceneActive, int damage, bool mapped, bool exists, bool dead) {
        if (cutsceneActive || damage <= 0) return HostHit::Ignore;
        if (!mapped) return HostHit::NotMapped;
        if (!exists) return HostHit::Gone;
        return dead ? HostHit::AlreadyDead : HostHit::Apply;
    }
    static constexpr const char* HostHitText(HostHit h) {
        switch (h) {
            case HostHit::Apply: return "applied";
            case HostHit::Ignore: return "cutscene active or empty hit";
            case HostHit::NotMapped: return "net id not mapped to an original ped";
            case HostHit::Gone: return "original ped no longer exists";
            case HostHit::AlreadyDead: return "original ped already dead";
        }
        return "";
    }

    static uint32_t DamageOnHost(const EntityDamagePayload& hit, uint32_t hostHealth) {
        if (hit.damage <= 0) return 0;
        // Legacy clients use this bit for inferred headshots. It requests a
        // lethal hit against the original ped, whose health can differ from the replica.
        return hit.isHeadshot ? std::max(hostHealth, 200u)
                             : std::min(static_cast<uint32_t>(hit.damage), kMaxDamage);
    }

    // A replica seated in a (replicated) car is knocked about by the car itself while it settles,
    // lands or is nudged by the interpolation: the occupant lost ~27 hp on every frame, the Host
    // value was written back every frame, and the log filled with "not attributed" lines. Seated
    // replicas ignore collision damage; the Host owns their health and vehicle damage syncs apart.
    //
    // A replica that is ragdolling (a replayed Host knockdown, or the game's own hit reaction) is
    // likewise hurt by the fall and the ground: 1-4 hp that the Host never lost, logged as damage
    // "not attributed to the local player". Ragdoll plus a short tail is collision-proof too;
    // bullets still hurt (that is how the Partner's own hits are measured).
    static constexpr uint32_t kRagdollProofTailMs = 500;
    static constexpr bool WantCollisionProof(bool seatedInVehicleReplica, bool ragdollingOrTail = false) {
        return seatedInVehicleReplica || ragdollingOrTail;
    }
    static bool RagdollProofActive(bool ragdollingNow, uint32_t untilMs, uint32_t nowMs) {
        return ragdollingNow || (untilMs != 0 && static_cast<int32_t>(nowMs - untilMs) < 0);
    }

    // At most one "damage not from the local player" telemetry line per replica per interval.
    static constexpr uint32_t kUnattributedLogMs = 2000;
    static bool ShouldLogUnattributed(uint32_t lastLogMs, uint32_t nowMs) {
        return lastLogMs == 0 || nowMs - lastLogMs >= kUnattributedLogMs;
    }

    static bool IsRecent(uint32_t stamp, uint32_t nowMs, uint32_t duration) {
        return stamp != 0 && nowMs - stamp < duration;
    }

    static bool ShouldRetaliate(uint16_t flags, uint32_t lastHitMs, uint32_t nowMs,
                                bool targetAlive, float distance) {
        constexpr uint16_t required = NPF_MISSION_PED | NPF_SHOOTING | NPF_ENEMY;
        return targetAlive && (flags & required) == required && distance < 32.0f &&
               IsRecent(lastHitMs, nowMs, kRetaliationMs);
    }

    // The Host's game only knows his own player as a target, so an enemy firing past a Partner in
    // front of him would never hurt that Partner. He picks the nearer player, as he would alone;
    // once he picked the Partner it takes more to change his mind, so his aim does not flicker.
    static constexpr float kPickRange = 25.0f;
    static constexpr float kPickNearerBy = 2.0f;

    // A companion shoots in missions too, so the Host has to say who is an enemy.
    // One marked as a friend stays a friend, whomever his bullets hit.
    enum class Mark { None, Red, Other };
    static bool IsEnemy(bool inPlayerGroup, Mark mark, bool hurtPlayer, bool orderedAtPlayer) {
        return !inPlayerGroup && (mark == Mark::Red || (mark == Mark::None && (hurtPlayer || orderedAtPlayer)));
    }

    // What SET_CHAR_RELATIONSHIP(ped, level, group) says about the player: group 0 is his, 5 is hate,
    // 0 to 2 are respect, like and companion.
    enum class Feeling { Unsaid, Likes, Hates };
    static Feeling FeelingFor(uint32_t level, uint32_t group) {
        if (group != 0) return Feeling::Unsaid;
        return level == 5 ? Feeling::Hates : level <= 2 ? Feeling::Likes : Feeling::Unsaid;
    }

    static bool PicksPartner(uint16_t flags, bool picked, bool targetAlive, float toPartner, float toHost) {
        constexpr uint16_t required = NPF_MISSION_PED | NPF_SHOOTING | NPF_ENEMY;
        const float margin = picked ? 0.0f : kPickNearerBy;
        return targetAlive && (flags & required) == required && toPartner < kPickRange &&
               toPartner + margin < toHost;
    }
};

} // namespace gciv::policy
