#pragma once

// Host-side mission combat helpers, extracted from world_sync.hpp so the
// world-sync god header stays reviewable. Covers the +0.8x mission enemy
// reinforcement scaling and the Partner death-guard auto-revive.
//
// No game-header or world_sync.hpp dependency: every cross-subsystem action
// (cutscene state, host position, notifications, fade-regroup) is injected
// through lightweight std::function hooks, so there is ZERO circular include.

#include "iv_natives.hpp"
#include "../shared/sync_policies.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

namespace gciv {

struct CombatCoopHooks {
    // True while a Host-driven cutscene is active.
    std::function<bool()> hostCutsceneActive;
    // True while the Partner is inside a cutscene.
    std::function<bool()> partnerInCutscene;
    // True while a smooth fade regroup is running.
    std::function<bool()> fadeRegroupActive;
    // Number of connected remote players.
    std::function<size_t()> remotePlayerCount;
    // Append every remote player ped handle to the vector.
    std::function<void(std::vector<iv::Ped>&)> collectRemotePeds;
    // Host world-state position; false when the Host has no state yet.
    std::function<bool(float&, float&, float&)> getHostStatePos;
    // Local toast notification.
    std::function<void(const std::string&)> notify;
    // Start a smooth fade regroup at (x,y,z).
    std::function<void(float, float, float, uint32_t, int8_t, uint32_t)> beginFadeRegroup;
};

class CombatCoopHelper {
public:
    void Configure(CombatCoopHooks hooks) { hooks_ = std::move(hooks); }

    void Reset() {
        lastEnemyScaleMs_ = 0;
        hostScaledEnemies_.clear();
        hostReinforcementPeds_.clear();
        lastPartnerReviveMs_        = 0;
        partnerReviveShieldUntilMs_ = 0;
        partnerReviveShieldActive_  = false;
    }

    // Host enemy cloning disabled: GTA IV's scripted fistfights & indoor brawls
    // break completely when extra enemies are cloned mid-encounter.
    void TickHostEnemyScaling(uint32_t /*nowMs*/, iv::Ped /*localPed*/) {
        if (!hostScaledEnemies_.empty()) hostScaledEnemies_.clear();
        if (!hostReinforcementPeds_.empty()) hostReinforcementPeds_.clear();
    }

    // Partner: prevent death by intercepting just before the lethal blow and
    // granting a short invincibility shield, then regroup to the Host if far.
    void TickPartnerDeathGuard(uint32_t nowMs, iv::Ped localPed, bool recentlyHitByPlayer) {
        const bool partnerInCut = hooks_.partnerInCutscene ? hooks_.partnerInCutscene() : false;
        const bool fadeActive   = hooks_.fadeRegroupActive ? hooks_.fadeRegroupActive() : false;

        if (partnerReviveShieldActive_ && static_cast<int32_t>(nowMs - partnerReviveShieldUntilMs_) >= 0) {
            partnerReviveShieldActive_ = false;
            if (!partnerInCut && !fadeActive) {
                iv::SetCharInvincible(localPed, false);
            }
        }
        if (recentlyHitByPlayer || partnerInCut || fadeActive || !iv::DoesCharExist(localPed) || iv::IsCharDead(localPed)) {
            return;
        }
        uint32_t hp = 200;
        iv::GetCharHealth(localPed, &hp);
        // GTA IV ped health: 200 = 100%, <=100 = dead. Intercept just before death!
        if (hp > 0u && hp <= 112u &&
            (lastPartnerReviveMs_ == 0 || (nowMs - lastPartnerReviveMs_) >= 5000u)) {
            lastPartnerReviveMs_        = nowMs;
            partnerReviveShieldUntilMs_ = nowMs + 4500u;
            partnerReviveShieldActive_  = true;
            iv::SetCharHealth(localPed, 175);
            iv::SetCharInvincible(localPed, true);
            if (hooks_.notify) hooks_.notify("Downed! Co-op auto-revived (4.5s shield)");
            float hx = 0, hy = 0, hz = 0;
            if (hooks_.getHostStatePos && hooks_.getHostStatePos(hx, hy, hz) &&
                !iv::IsCharInAnyCar(localPed)) {
                float lx = 0, ly = 0, lz = 0;
                iv::GetCharCoordinates(localPed, &lx, &ly, &lz);
                if (Distance3D(lx, ly, lz, hx, hy, hz) > 45.0f) {
                    if (hooks_.beginFadeRegroup) {
                        hooks_.beginFadeRegroup(hx, hy, hz, 0, -2, nowMs);
                    }
                }
            }
        }
    }

private:
    static float Distance3D(float ax, float ay, float az, float bx, float by, float bz) {
        float dx = ax - bx, dy = ay - by, dz = az - bz;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    CombatCoopHooks hooks_{};
    uint32_t lastEnemyScaleMs_ = 0;
    std::unordered_set<iv::Ped> hostScaledEnemies_;
    std::vector<iv::Ped>        hostReinforcementPeds_;
    uint32_t lastPartnerReviveMs_        = 0;
    uint32_t partnerReviveShieldUntilMs_ = 0;
    bool     partnerReviveShieldActive_  = false;
};

} // namespace gciv
