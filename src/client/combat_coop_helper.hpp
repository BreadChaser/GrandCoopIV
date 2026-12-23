#pragma once

// Host-side mission combat helpers, extracted from world_sync.hpp so the
// world-sync god header stays reviewable. Covers the +0.8x mission enemy
// reinforcement scaling and the Partner death-guard auto-revive.
//
// No game-header or world_sync.hpp dependency: every cross-subsystem action
// (cutscene state, host position, notifications, fade-regroup) is injected
// through lightweight std::function hooks, so there is ZERO circular include.

#include "iv_natives.hpp"
#include "script_attack_orders.hpp"
#include "../shared/sync_policies.hpp"
#include "../shared/reinforcement_policy.hpp"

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
        ClearReinforcements();
        lastPartnerReviveMs_        = 0;
        partnerReviveShieldUntilMs_ = 0;
        partnerReviveShieldActive_  = false;
    }

    void RemoveExtras() {
        for (auto ped : hostReinforcementPeds_) {
            if (!iv::DoesCharExist(ped)) continue;
            if (!iv::IsCharDead(ped)) iv::ClearCharTasks(ped);
            if (!iv::IsCharInAnyCar(ped)) iv::DeleteChar(&ped);
            if (iv::DoesCharExist(ped)) iv::MarkCharAsNoLongerNeeded(&ped);
        }
        hostReinforcementPeds_.clear();
    }

    void ClearReinforcements() {
        RemoveExtras();
        hostScaledEnemies_.clear();
        lastEnemyScaleMs_ = 0;
    }

    void TickHostEnemyScaling(uint32_t nowMs, iv::Ped localPed, const WorldStatePayload& world) {
        if (!iv::GetMissionFlag()) {
            if (!hostScaledEnemies_.empty()) ClearReinforcements();
            return;
        }
        if (!hooks_.remotePlayerCount || !hooks_.remotePlayerCount()) {
            if (!hostReinforcementPeds_.empty()) {
                RemoveExtras();
            }
            return;
        }
        if (nowMs - lastEnemyScaleMs_ < 1500u) return;
        lastEnemyScaleMs_ = nowMs;
        if ((hooks_.hostCutsceneActive && hooks_.hostCutsceneActive()) ||
            !iv::IsScreenFadedIn() || !iv::IsPlayerControlOn(iv::GetPlayerId()) ||
            !iv::DoesCharExist(localPed) || iv::IsCharDead(localPed) ||
            iv::IsCharInMeleeCombat(localPed) || hostScaledEnemies_.size() >= 10) return;
        uint32_t interior = 0;
        iv::GetInteriorFromChar(localPed, &interior);
        if (interior) return;
        uint32_t wanted = 0;
        iv::StoreWantedLevel(iv::GetPlayerId(), &wanted);
        if (wanted) return; // cops are not mission enemies; never clone them
        // Forget extras that are gone so reused handles are not mistaken for clones.
        hostReinforcementPeds_.erase(
            std::remove_if(hostReinforcementPeds_.begin(), hostReinforcementPeds_.end(),
                           [](iv::Ped p) {
                if (!iv::DoesCharExist(p)) return true;
                if (!iv::IsCharDead(p)) return false;
                iv::MarkCharAsNoLongerNeeded(&p);
                return true;
            }),
            hostReinforcementPeds_.end());
        float hx, hy, hz;
        iv::GetCharCoordinates(localPed, &hx, &hy, &hz);
        std::vector<iv::Ped> players;
        if (hooks_.collectRemotePeds) hooks_.collectRemotePeds(players);
        const bool nearby = std::any_of(players.begin(), players.end(), [&](iv::Ped p) {
            if (!iv::DoesCharExist(p) || iv::IsCharDead(p)) return false;
            float x, y, z;
            iv::GetCharCoordinates(p, &x, &y, &z);
            return Distance3D(hx, hy, hz, x, y, z) <= 95.f;
        });
        if (!nearby) return;
        std::vector<iv::Ped> all, originals;
        iv::GetAllPedHandles(all);
        if (all.size() >= 70) return;
        std::unordered_set<iv::Ped> skip(players.begin(), players.end());
        skip.insert(localPed);
        skip.insert(hostReinforcementPeds_.begin(), hostReinforcementPeds_.end());
        for (auto p : all) {
            if (skip.count(p) || IVHooks::Instance().IsPedAmbient(p) || iv::IsCharDead(p) ||
                iv::IsCharInAnyCar(p) || !iv::IsPedInCombat(p) || iv::IsCharInMeleeCombat(p)) continue;
            float x, y, z;
            iv::GetCharCoordinates(p, &x, &y, &z);
            if (Distance3D(hx, hy, hz, x, y, z) > 85.f ||
                !policy::Reinforcements::Marked(world, nowMs, x, y, z)) continue;
            iv::GetInteriorFromChar(p, &interior);
            if (interior) continue;
            uint32_t item = 0;
            iv::GetCurrentCharWeapon(p, &item);
            if (policy::AimShootAnimPolicy::IsRangedFirearm(item)) originals.push_back(p);
        }
        size_t allowance = policy::Reinforcements::Allowance(
            originals.size(), hostScaledEnemies_.size(), all.size(),
            hostReinforcementPeds_.size(), wanted);
        for (auto src : originals) {
            if (!allowance) break;
            if (!hostScaledEnemies_.count(src) && SpawnExtra(src, localPed)) {
                hostScaledEnemies_.insert(src);
                --allowance;
            }
        }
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
    bool SpawnExtra(iv::Ped src, iv::Ped localPed) {
        uint32_t model = 0, wep = 0;
        iv::GetCharModel(src, &model);
        iv::GetCurrentCharWeapon(src, &wep);
        if (model == 0 || !iv::IsThisModelAPed(model)) return false;
        if (model == iv::Models::StoryProtagonistForEpisode(0) ||
            model == iv::Models::StoryProtagonistForEpisode(1) ||
            model == iv::Models::StoryProtagonistForEpisode(2) ||
            model == iv::Models::MultiplayerMale() ||
            model == iv::Models::MultiplayerFemale()) {
            return false;
        }
        if (!iv::HasModelLoaded(model)) return false;
        float x = 0, y = 0, z = 0, ground = 0;
        iv::GetOffsetFromCharInWorldCoords(src, 2.5f, -1.f, 0.f, &x, &y, &z);
        if (!policy::WireSanitizer::IsValidWorldPos(x, y, z) ||
            !iv::GetGroundZFor3dCoord(x, y, z + 2.f, &ground) ||
            !(std::fabs(ground - (z - 1.f)) <= 1.f)) return false;
        uint32_t room = 0;
        iv::GetInteriorAtCoords(x, y, ground + 1.f, &room);
        if (room) return false;
        iv::Ped clone = 0;
        iv::CreateChar(4, model, x, y, ground + 0.1f, &clone, true);
        if (!iv::DoesCharExist(clone)) return false;
        iv::SetCharDefaultComponentVariation(clone);
        iv::SetCharHealth(clone, 200);
        if (policy::IsValidGiveableWeapon(wep)) {
            iv::GiveWeaponToChar(clone, wep, 250, false);
            iv::SetCurrentCharWeapon(clone, wep, true);
        }
        iv::SetCharRelationshipGroup(clone, 25); // RG_MISSION_ENEMY
        iv::SetCharRelationship(clone, 5, 0);    // HATE player
        iv::TaskCombat(clone, localPed);
        ScriptAttackOrders::Instance().Note(clone);
        hostReinforcementPeds_.push_back(clone);
        GCIV_LOG("CombatCoop: extra enemy ped=%d model=0x%08X at (%.1f,%.1f,%.1f), %u alive", clone, model, x, y, ground,
                 static_cast<unsigned>(hostReinforcementPeds_.size()));
        return true;
    }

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
