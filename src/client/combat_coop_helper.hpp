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

    // Host: +0.8x mission enemy reinforcement scaling. Throttled to 1500ms.
    void TickHostEnemyScaling(uint32_t nowMs, iv::Ped localPed) {
        if (nowMs - lastEnemyScaleMs_ < 1500u) return;
        lastEnemyScaleMs_ = nowMs;

        const bool inMission = iv::GetMissionFlag();
        const bool hostInCut = hooks_.hostCutsceneActive ? hooks_.hostCutsceneActive() : false;
        const size_t remoteCount = hooks_.remotePlayerCount ? hooks_.remotePlayerCount() : 0;
        if (!inMission || hostInCut || remoteCount == 0) {
            if (!inMission) {
                hostScaledEnemies_.clear();
                hostReinforcementPeds_.clear();
            }
            return;
        }

        // Prune dead/deleted reinforcement handles
        for (auto it = hostReinforcementPeds_.begin(); it != hostReinforcementPeds_.end();) {
            if (!iv::DoesCharExist(*it) || iv::IsCharDead(*it)) it = hostReinforcementPeds_.erase(it);
            else ++it;
        }
        std::unordered_set<iv::Ped> skipPeds;
        skipPeds.insert(localPed);
        if (hooks_.collectRemotePeds) {
            std::vector<iv::Ped> remotePeds;
            hooks_.collectRemotePeds(remotePeds);
            for (iv::Ped rp : remotePeds) {
                if (rp != 0) skipPeds.insert(rp);
            }
        }
        for (iv::Ped rp : hostReinforcementPeds_) skipPeds.insert(rp);

        float hx = 0, hy = 0, hz = 0;
        iv::GetCharCoordinates(localPed, &hx, &hy, &hz);
        std::vector<iv::Ped> allPeds;
        iv::GetAllPedHandles(allPeds);
        if (allPeds.size() >= 70u) return;

        std::vector<iv::Ped> activeOrigEnemies;
        for (iv::Ped p : allPeds) {
            if (skipPeds.count(p) || iv::IsCharDead(p) || iv::IsCharInAnyCar(p)) continue;
            if (!iv::IsPedInCombat(p) && !iv::IsCharShooting(p)) continue;
            float px = 0, py = 0, pz = 0;
            iv::GetCharCoordinates(p, &px, &py, &pz);
            if (Distance3D(hx, hy, hz, px, py, pz) > 85.0f) continue;
            hostScaledEnemies_.insert(p);
            activeOrigEnemies.push_back(p);
        }
        if (activeOrigEnemies.empty()) return;

        // +0.8x reinforcement scaling (1.8x total enemies, capped at +10 per mission encounter)
        size_t targetExtra = std::min<size_t>(10u, (hostScaledEnemies_.size() * 8u) / 10u);
        size_t spawnedThisTick = 0;
        size_t attempts = 0;
        const size_t maxAttempts = activeOrigEnemies.size() * 2u + 4u;
        while (hostReinforcementPeds_.size() < targetExtra && spawnedThisTick < 2u &&
               allPeds.size() + spawnedThisTick < 72u && attempts < maxAttempts) {
            iv::Ped src = activeOrigEnemies[(hostReinforcementPeds_.size() + attempts) % activeOrigEnemies.size()];
            ++attempts;
            uint32_t model = 0, wep = 0;
            iv::GetCharModel(src, &model);
            iv::GetCurrentCharWeapon(src, &wep);
            if (model == 0 || !iv::IsThisModelAPed(model)) continue;
            if (model == iv::Models::StoryProtagonistForEpisode(0) ||
                model == iv::Models::StoryProtagonistForEpisode(1) ||
                model == iv::Models::StoryProtagonistForEpisode(2) ||
                model == iv::Models::MultiplayerMale() ||
                model == iv::Models::MultiplayerFemale()) {
                continue;
            }
            if (!iv::HasModelLoaded(model)) continue;
            float sx = 0, sy = 0, sz = 0;
            iv::GetCharCoordinates(src, &sx, &sy, &sz);
            float ang = static_cast<float>(hostReinforcementPeds_.size() * 137 % 360) * 0.01745329f;
            iv::Ped clone = 0;
            iv::CreateChar(4, model, sx + std::cos(ang) * 2.2f, sy + std::sin(ang) * 2.2f, sz, &clone, true);
            if (!iv::DoesCharExist(clone)) continue;
            iv::SetCharDefaultComponentVariation(clone);
            iv::SetCharHealth(clone, 200);
            if (policy::IsValidGiveableWeapon(wep)) {
                iv::GiveWeaponToChar(clone, wep, 250, false);
                iv::SetCurrentCharWeapon(clone, wep, true);
            }
            iv::SetCharRelationshipGroup(clone, 25); // RG_MISSION_ENEMY
            iv::SetCharRelationship(clone, 5, 0);    // HATE player
            iv::TaskCombat(clone, localPed);
            hostReinforcementPeds_.push_back(clone);
            ++spawnedThisTick;
        }
    }

    // Partner: prevent death by intercepting just before the lethal blow and
    // granting a short invincibility shield, then regroup to the Host if far.
    void TickPartnerDeathGuard(uint32_t nowMs, iv::Ped localPed) {
        const bool partnerInCut = hooks_.partnerInCutscene ? hooks_.partnerInCutscene() : false;
        const bool fadeActive   = hooks_.fadeRegroupActive ? hooks_.fadeRegroupActive() : false;

        if (partnerReviveShieldActive_ && static_cast<int32_t>(nowMs - partnerReviveShieldUntilMs_) >= 0) {
            partnerReviveShieldActive_ = false;
            if (!partnerInCut && !fadeActive) {
                iv::SetCharInvincible(localPed, false);
            }
        }
        if (partnerInCut || fadeActive || !iv::DoesCharExist(localPed) || iv::IsCharDead(localPed)) {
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
