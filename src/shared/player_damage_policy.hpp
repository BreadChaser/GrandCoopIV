#pragma once

#include "protocol.hpp"

#include <algorithm>

namespace gciv::policy {

struct PlayerDamagePolicy {
    static constexpr uint32_t kReplicaHealth = 1000;
    static constexpr uint32_t kMaxDamage = 255;

    static bool CanFight(const PlayerStatePayload& state) {
        return (state.flags & (PF_PLAYER_DAMAGE | PF_DEAD | PF_IN_CUTSCENE)) == PF_PLAYER_DAMAGE &&
               state.reserved != 0;
    }

    static bool CanRelay(bool enabled, const PlayerStatePayload& attacker,
                         const PlayerStatePayload& target, const PlayerHitPayload& hit) {
        // A live projectile can hit on the same frame its owner dies.
        const bool attackerReady = (attacker.flags & (PF_PLAYER_DAMAGE | PF_IN_CUTSCENE)) == PF_PLAYER_DAMAGE &&
                                   attacker.reserved != 0;
        return enabled && attackerReady && CanFight(target) && attacker.episode == target.episode &&
               attacker.playerId != target.playerId && target.playerId == hit.targetPlayerId &&
               CanApply(hit, target.reserved);
    }

    static bool CanApply(const PlayerHitPayload& hit, uint16_t life) {
        return life != 0 && hit.life == life && Counts(static_cast<PlayerHitKind>(hit.kind), hit.damage) &&
               hit.kind >= static_cast<uint8_t>(PlayerHitKind::Melee) &&
               hit.kind <= static_cast<uint8_t>(PlayerHitKind::Explosion);
    }

    // A car that rolls against a teammate getting out does a point or two: no reason to knock him over.
    static constexpr uint32_t kMinVehicleHit = 5;
    static bool Counts(PlayerHitKind kind, uint32_t damage) {
        return damage >= (kind == PlayerHitKind::Vehicle ? kMinVehicleHit : 1u);
    }

    static uint32_t ObservedDamage(uint32_t health, bool localSource) {
        return localSource && health < kReplicaHealth ? std::min(kReplicaHealth - health, kMaxDamage) : 0;
    }

    static bool HasRemoteDriver(const PlayerStatePayload& state, uint64_t ageMs) {
        return (state.flags & (PF_IN_VEHICLE | PF_DEAD)) == PF_IN_VEHICLE &&
               state.seatIndex == -1 && state.vehNetId != 0 && ageMs < 1200;
    }

    static bool DrivesTarget(const PlayerStatePayload& state, uint64_t age, uint32_t vehicle) {
        return HasRemoteDriver(state, age) &&
               !(state.flags & PF_IN_CUTSCENE) && state.vehNetId == vehicle;
    }

    static PlayerHitKind HitKind(uint32_t weapon) {
        // GTA IV eWeaponType. Explosion, fire, grenade, molotov and rocket
        // all arrive as separate weapon IDs depending on the source.
        if (weapon == 49 || weapon == 50) return PlayerHitKind::Vehicle;
        if (weapon == 51 || (weapon >= 4 && weapon <= 6) || (weapon >= 18 && weapon <= 19) ||
            weapon == 25 || weapon == 28 || weapon == 36 || weapon == 38) return PlayerHitKind::Explosion;
        return weapon <= 3 || weapon == 24 || weapon == 56 ? PlayerHitKind::Melee : PlayerHitKind::Bullet;
    }

    static bool IsSecondaryFall(uint32_t weapon, uint32_t lastReplicaImpactMs, uint32_t nowMs) {
        constexpr uint32_t kFallDamageWeapon = 54;
        return weapon == kFallDamageWeapon && lastReplicaImpactMs != 0 &&
               nowMs - lastReplicaImpactMs < 1500;
    }

    static uint32_t ReactionMs(PlayerHitKind kind) {
        switch (kind) {
            case PlayerHitKind::Melee: return 400;
            case PlayerHitKind::Bullet: return 250;
            case PlayerHitKind::Vehicle: return 1100;
            case PlayerHitKind::Explosion: return 1400;
        }
        return 0;
    }
};

} // namespace gciv::policy
