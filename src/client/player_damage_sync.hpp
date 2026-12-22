#pragma once

#include "../shared/player_damage_policy.hpp"
#include "net_client.hpp"
#include "player_damage_filter.hpp"

#include <functional>
#include <utility>

namespace gciv {

class PlayerDamageSync {
public:
    // A teammate's copy was hit on this screen; the game still knows by whom.
    std::function<void(iv::Ped)> onHurt;

    void Reset() {
        auto keep = std::move(onHurt);
        *this = {};
        onHurt = std::move(keep);
        PlayerDamageFilter::Instance().Clear();
    }

    void SetFeatures(uint16_t features) {
        enabled_ = (features & SF_PLAYER_DAMAGE) && PlayerDamageFilter::Instance().Available();
    }

    void ObserveLocal(iv::Ped localPed, bool alive, uint32_t nowMs) {
        if (localPed_ != localPed || (alive && !wasAlive_)) {
            if (++life_ == 0) ++life_;
            recentHitMs_ = 0;
            lastAliveMs_ = 0;
        }
        localPed_ = localPed;
        wasAlive_ = alive;
        if (alive) lastAliveMs_ = nowMs ? nowMs : 1u;
    }

    void WriteState(PlayerStatePayload& state) const {
        if (!enabled_) return;
        state.reserved = life_;
        state.flags |= PF_PLAYER_DAMAGE;
    }

    bool HasRecentHit(uint32_t nowMs) const {
        return recentHitMs_ != 0 && nowMs - recentHitMs_ < 2000;
    }

    void ApplyHit(const PlayerHitPayload& hit, uint32_t senderId, iv::Ped ped, uint32_t nowMs) {
        ObserveLocal(ped, !iv::IsCharDead(ped), nowMs);
        if (!enabled_ || !wasAlive_ || !policy::PlayerDamagePolicy::CanApply(hit, life_)) return;
        const auto kind = static_cast<PlayerHitKind>(hit.kind);
        recentHitMs_ = nowMs ? nowMs : 1;
#if defined(GCIV_DEV_TELEMETRY)
        uint32_t before = 0;
        iv::GetCharHealth(ped, &before);
#endif
        iv::DamageChar(ped, hit.damage, true);
        if (!iv::IsCharDead(ped) && !iv::IsCharInAnyCar(ped) && !iv::IsPedRagdoll(ped)) {
            iv::SwitchPedToRagdoll(ped, policy::PlayerDamagePolicy::ReactionMs(kind));
        }
#if defined(GCIV_DEV_TELEMETRY)
        uint32_t after = 0;
        iv::GetCharHealth(ped, &after);
        GCIV_LOG("Friendly fire: received source=%u kind=%u damage=%u hp=%u->%u ragdoll=%d",
                 senderId, hit.kind, hit.damage, before, after, iv::IsPedRagdoll(ped));
#else
        (void)senderId;
#endif
    }

    template<typename Remote>
    void Capture(Remote& remote, iv::Ped localPed, bool canPlay, uint32_t nowMs, NetClient& net) const {
        using Policy = policy::PlayerDamagePolicy;
        const bool recentlyAlive = lastAliveMs_ != 0 && nowMs - lastAliveMs_ < 150u;
        const bool canDamage = enabled_ && canPlay && recentlyAlive && Policy::CanFight(remote.state) &&
                               nowMs - remote.lastStateMs < 1200;
        if (canDamage != remote.acceptsPlayerDamage) {
            remote.acceptsPlayerDamage = canDamage;
            iv::SetCharInvincible(remote.ped, !canDamage);
            iv::SetCharProofs(remote.ped, !canDamage, !canDamage, !canDamage, !canDamage, !canDamage);
            iv::SetCharNeverTargetted(remote.ped, !canDamage);
            // The engine skips same-group peds when finding a melee target.
            iv::SetCharRelationshipGroup(remote.ped, canDamage ? 1u : 0u);
            if (canDamage) {
                iv::SetCharSuffersCriticalHits(remote.ped, false);
                iv::SetCharMaxHealth(remote.ped, Policy::kReplicaHealth);
                iv::SetCharHealth(remote.ped, Policy::kReplicaHealth);
                iv::ClearCharLastDamageEntity(remote.ped);
            }
        }
        if (!canDamage) return;

        uint32_t health = 0;
        iv::GetCharHealth(remote.ped, &health);
        if (health >= Policy::kReplicaHealth) return;
        if (onHurt) onHurt(remote.ped); // before the attacker is cleared below
        const auto* data = IVHooks::Instance().PedAddress(remote.ped);
        const bool localSource = iv::HasCharBeenDamagedByChar(remote.ped, localPed);
        const uint32_t damage = Policy::ObservedDamage(health, localSource);
        if (damage && data) {
            // HAS_CHAR_BEEN_DAMAGED_BY_WEAPON compares this CPhysical byte.
            const auto kind = Policy::HitKind(data[0x1EC]);
            const PlayerHitPayload hit{remote.playerId, remote.state.reserved,
                                       static_cast<uint8_t>(kind), static_cast<uint8_t>(damage)};
            net.SendReliable(MsgType::PlayerHit, hit);
            remote.playerHitReactionEnd = nowMs + Policy::ReactionMs(kind);
#if defined(GCIV_DEV_TELEMETRY)
            GCIV_LOG("Friendly fire: observed target=%u kind=%u weapon=%u damage=%u",
                     remote.playerId, hit.kind, data[0x1EC], hit.damage);
#endif
        }
        iv::SetCharHealth(remote.ped, Policy::kReplicaHealth);
        iv::ClearCharLastDamageEntity(remote.ped);
    }

    template<typename Players, typename Lookup>
    void PublishActors(iv::Ped localPed, const Players& players, bool canPlay, uint32_t nowMs,
                       Lookup lookupVehicle) const {
        std::array<PlayerDamageFilter::Actor, 32> others{};
        size_t index = 0;
        auto& hooks = IVHooks::Instance();
        for (const auto& entry : players) {
            const auto& remote = entry.second;
            const auto* ped = hooks.PedAddress(remote.ped);
            const auto* car = ped ? DriverVehicle(remote.ped) : nullptr;
            if (!car && policy::PlayerDamagePolicy::HasRemoteDriver(remote.state, nowMs - remote.lastStateMs)) {
                // A synced vehicle can already be moving while the peer's
                // avatar streams or is still finishing its entry animation.
                car = hooks.VehicleAddress(lookupVehicle(remote.state.vehNetId));
            }
            if (!ped && !car) continue;
            others[index++] = {ped, car, remote.acceptsPlayerDamage && canPlay};
            if (index == others.size()) break;
        }
        PlayerDamageFilter::Instance().SetActors(
            {hooks.PedAddress(localPed), DriverVehicle(localPed), false}, others);
    }

    static const uint8_t* DriverVehicle(iv::Ped ped) {
        if (!iv::IsCharInAnyCar(ped)) return nullptr;
        iv::Vehicle vehicle = 0;
        iv::StoreCarCharIsInNoSave(ped, &vehicle);
        if (!iv::DoesVehicleExist(vehicle)) return nullptr;
        iv::Ped driver = 0;
        iv::GetDriverOfCar(vehicle, &driver);
        if (driver != ped) return nullptr;
        return IVHooks::Instance().VehicleAddress(vehicle);
    }

private:
    bool enabled_ = false;
    bool wasAlive_ = false;
    iv::Ped localPed_ = 0;
    uint16_t life_ = 0;
    uint32_t recentHitMs_ = 0;
    uint32_t lastAliveMs_ = 0;
};

} // namespace gciv
