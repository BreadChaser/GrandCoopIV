#pragma once
// Playtest-only Host hotkeys for the private rig (tools/playtest). Compiled only with
// -DGCIV_PLAYTEST; release builds never contain this code.
#ifdef GCIV_PLAYTEST

#include "iv_natives.hpp"
#include "world_env_helpers.hpp"
#include "iv_hooks.hpp"
#include "../shared/playtest_aim_policy.hpp"
#include "../shared/playtest_jump_policy.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace gciv {

class PlaytestHotkeys {
public:
    using ToastFn = std::function<void(const std::string&)>;

    static PlaytestHotkeys& Instance() {
        static PlaytestHotkeys inst;
        return inst;
    }

    // Ctrl+F11: spawn a sedan beside the Host and seat the Host as driver.
    void RequestCar(uint32_t nowMs, const ToastFn& toast) {
        carModel_ = iv::Models::DefaultFallbackCar();
        iv::RequestModel(carModel_);
        carRequestedMs_ = nowMs ? nowMs : 1u;
        toast("Playtest: spawning car...");
    }

    // Ctrl+F12: jump to the next story contact or objective blip.
    void JumpToNextMissionBlip(uint32_t nowMs, const ToastFn& toast, const std::vector<iv::Blip>& playerBlips) {
        using P = policy::PlaytestJumpPolicy;
        std::vector<P::Target> targets = CollectTargets(playerBlips);
        if (targets.empty()) {
            toast("Playtest: no contact or objective blips.");
            return;
        }
        const size_t i = P::NextIndex(jumpPresses_++, targets.size());
        const P::Target& t = targets[i];
        // Land beside a contact marker (walking in starts the mission), but dead centre on an
        // objective so the mission script's locate check sees the arrival.
        const float side = policy::MissionBlipPolicy::IsContact(t.sprite) ? 3.0f : 0.0f;
        jump_ = {t.x + side, t.y, t.z, nowMs ? nowMs : 1u};
        WarpLocal(jump_.x, jump_.y, jump_.z + 1.0f);
        char msg[96];
        std::snprintf(msg, sizeof(msg), "Playtest: jump %u/%u to sprite %u (%.0f, %.0f)",
                      static_cast<unsigned>(i + 1), static_cast<unsigned>(targets.size()),
                      t.sprite, t.x, t.y);
        toast(msg);
    }

    // Ctrl+F3: open the game's save menu (pick a slot with Return), so a passed mission
    // becomes a new checkpoint.
    void OpenSaveMenu(const ToastFn& toast) {
        iv::ActivateSaveMenu();
        toast("Playtest: save menu opened.");
    }

    // Ctrl+F10: drop the local player's weapons (tests weapon re-sync).
    void StripWeapons(const ToastFn& toast) {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;
        iv::RemoveAllCharWeapons(me);
        toast("Playtest: weapons removed.");
    }

    // Ctrl+F5: give the local player an SMG (weapon 13), a weapon the story saves do not carry
    // (tests that a Partner's own weapons are saved on the server and restored after a restart).
    void GiveTestWeapon(const ToastFn& toast) {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;
        iv::GiveWeaponToChar(me, 13u, 240u, false);
        toast("Playtest: SMG given.");
    }

    // Ctrl+F4: either role. Face the nearest living ped (not a co-op player) and fire one real
    // bullet at its head, so the game's own damage path runs and the Partner-kill sync gets tested.
    // isReplica: Partner only, true for a synced copy of a Host ped; those are preferred over
    // local ambient peds (ambient peds are not shared, so a kill on one proves nothing).
    void AimShot(uint32_t nowMs, const ToastFn& toast, const std::vector<iv::Ped>& remotePeds,
                 const std::function<bool(iv::Ped)>& isReplica) {
        using P = policy::PlaytestAimPolicy;
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me)) {
            GCIV_LOG("Playtest: aimshot no target");
            return;
        }
        float mx = 0, my = 0, mz = 0, mh = 0;
        iv::GetCharCoordinates(me, &mx, &my, &mz);
        iv::GetCharHeading(me, &mh);
        std::vector<iv::Ped> all;
        iv::GetAllPedHandles(all);
        std::vector<P::Candidate> cands;
        for (iv::Ped p : all) {
            if (p == me || iv::IsCharDead(p)) continue;
            if (std::find(remotePeds.begin(), remotePeds.end(), p) != remotePeds.end()) continue;
            float x = 0, y = 0, z = 0;
            iv::GetCharCoordinates(p, &x, &y, &z);
            cands.push_back({p, x, y, z, isReplica && isReplica(p)});
        }
        const int idx = P::Choose(mx, my, mz, mh, cands);
        if (idx < 0) {
            GCIV_LOG("Playtest: aimshot no target");
            toast("Playtest: aimshot found no ped within 40 m.");
            return;
        }
        const P::Candidate& t = cands[static_cast<size_t>(idx)];
        uint32_t hp = 0;
        iv::GetCharHealth(t.handle, &hp);
        const float dist = Math::Dist3D(mx, my, mz, t.x, t.y, t.z);
        iv::SetCharHeading(me, P::HeadingTo(mx, my, t.x, t.y));
        // Fire the player's own weapon at the target's chest so the hit is owned by the local
        // player (the Partner hit capture needs HasCharBeenDamagedByChar(target, localPed)).
        iv::FirePedWeapon(me, t.x, t.y, t.z + 0.2f);
        GCIV_LOG("Playtest: aimshot ped %d dist %.1f hp %u%s", static_cast<int>(t.handle), dist, hp,
                 t.replica ? " replica" : "");
        shots_.push_back({t.handle, hp, nowMs ? nowMs : 1u});
        char msg[96];
        std::snprintf(msg, sizeof(msg), "Playtest: aimshot ped %d (%.0f m)", static_cast<int>(t.handle), dist);
        toast(msg);
    }

    // Ctrl+F6: the game's own AI drives the Host's car to the first objective blip on real
    // roads, so drive legs count for the mission script and vehicle sync gets a real drive.
    // Press again to take the wheel back.
    void ToggleAutoDrive(const ToastFn& toast, const std::vector<iv::Blip>& playerBlips) {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || !iv::IsCharInAnyCar(me)) {
            toast("Playtest: autodrive needs the Host in a car.");
            return;
        }
        if (autoDriving_) {
            iv::ClearCharTasks(me);
            autoDriving_ = false;
            toast("Playtest: autodrive off.");
            return;
        }
        std::vector<policy::PlaytestJumpPolicy::Target> targets = CollectTargets(playerBlips);
        if (targets.empty() || policy::MissionBlipPolicy::IsContact(targets[0].sprite)) {
            toast("Playtest: no objective blip to drive to.");
            return;
        }
        iv::Vehicle v = 0;
        iv::StoreCarCharIsInNoSave(me, &v);
        const auto& t = targets[0];
        iv::TaskCarDriveToCoord(me, v, t.x, t.y, t.z, 16.0f, 4u, 6.0f);
        autoDriving_ = true;
        drive_ = {t.x, t.y, t.z, 0u};
        char msg[96];
        std::snprintf(msg, sizeof(msg), "Playtest: autodrive to sprite %u (%.0f, %.0f)", t.sprite, t.x, t.y);
        toast(msg);
    }

    // Ctrl+F7 (Host): add up to 3 armed hostile MISSION peds 15-20 m away (max 6 alive). Created
    // through the script CreateChar, so they are not ambient and PedSyncHelper streams them to
    // the Partner as replicas. Spawning waits for the model without blocking the tick.
    void SpawnArena(uint32_t nowMs, const ToastFn& toast) {
        if (arenaWant_ != 0) return;
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me)) return;
        PruneArena();
        arenaWant_ = policy::PlaytestAimPolicy::ArenaToSpawn(arena_.size());
        if (arenaWant_ == 0) { toast("Playtest: arena is full (6)."); return; }
        arenaModelIdx_ = 0;
        iv::RequestModel(iv::Joaat(kArenaModels[0]));
        arenaReqMs_ = nowMs ? nowMs : 1u;
    }

    // Ctrl+F8 (Host): delete every arena enemy.
    void ClearArena(const ToastFn& toast) {
        if (arenaWant_ != 0) {
            iv::MarkModelAsNoLongerNeeded(iv::Joaat(kArenaModels[arenaModelIdx_]));
            arenaWant_ = 0;
        }
        for (iv::Ped p : arena_) {
            if (iv::DoesCharExist(p)) iv::DeleteChar(&p);
        }
        arena_.clear();
        arenaTurn_ = 0;
        GCIV_LOG("Playtest: arena cleared");
        toast("Playtest: arena cleared.");
    }

    void Tick(uint32_t nowMs, const ToastFn& toast) {
        TickAimResults(nowMs);
        TickArena(nowMs, toast);
        TickCar(nowMs, toast);
        TickJumpGround(nowMs);
        TickJumpStance(nowMs);
        TickAutoDrive(nowMs, toast);
    }

private:
    struct PendingShot { iv::Ped ped; uint32_t hpBefore; uint32_t shotMs; };
    static constexpr const char* kArenaModels[] = {"m_y_gmaf_hi_01", "m_y_gru2_lo_01", "m_y_gtri_lo_01", "m_m_business_02"};
    static constexpr size_t kArenaModelCount = sizeof(kArenaModels) / sizeof(kArenaModels[0]);

    // About 0.6 s after a shot, log what happened to the target (a missing ped counts as dead).
    void TickAimResults(uint32_t nowMs) {
        for (size_t i = 0; i < shots_.size();) {
            const PendingShot s = shots_[i];
            if (!policy::PlaytestAimPolicy::ResultDue(s.shotMs, nowMs)) { ++i; continue; }
            uint32_t after = 0;
            bool dead = true;
            if (iv::DoesCharExist(s.ped)) {
                iv::GetCharHealth(s.ped, &after);
                dead = iv::IsCharDead(s.ped);
            }
            GCIV_LOG("Playtest: aimshot result ped %d hp %u->%u dead=%d", static_cast<int>(s.ped),
                     s.hpBefore, after, dead ? 1 : 0);
            shots_.erase(shots_.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }

    void PruneArena() {
        arena_.erase(std::remove_if(arena_.begin(), arena_.end(), [](iv::Ped p) {
            if (iv::DoesCharExist(p) && !iv::IsCharDead(p)) return false;
            if (iv::DoesCharExist(p)) { iv::Ped q = p; iv::MarkCharAsNoLongerNeeded(&q); }
            return true;
        }), arena_.end());
    }

    void TickArena(uint32_t nowMs, const ToastFn& toast) {
        if (arenaWant_ == 0) return;
        const uint32_t model = iv::Joaat(kArenaModels[arenaModelIdx_]);
        if (!iv::HasModelLoaded(model)) {
            if (nowMs - arenaReqMs_ <= 4000u) return;
            iv::MarkModelAsNoLongerNeeded(model);
            if (++arenaModelIdx_ >= kArenaModelCount) {
                arenaWant_ = 0;
                GCIV_LOG("Playtest: arena spawn failed (no model loaded)");
                toast("Playtest: arena model did not load.");
                return;
            }
            iv::RequestModel(iv::Joaat(kArenaModels[arenaModelIdx_]));
            arenaReqMs_ = nowMs;
            return;
        }
        const size_t want = arenaWant_;
        arenaWant_ = 0;
        iv::Ped me = iv::GetLocalPlayerPed();
        uint32_t room = 0;
        if (iv::DoesCharExist(me)) iv::GetInteriorFromChar(me, &room);
        if (!iv::DoesCharExist(me) || room != 0) {
            iv::MarkModelAsNoLongerNeeded(model);
            toast("Playtest: arena needs the Host outdoors.");
            return;
        }
        float hx = 0, hy = 0, hz = 0;
        iv::GetCharCoordinates(me, &hx, &hy, &hz);
        std::string ids;
        size_t made = 0;
        for (size_t i = 0; i < want; ++i) {
            float dx = 0, dy = 0;
            policy::PlaytestAimPolicy::ArenaOffset(i, want, arenaTurn_, &dx, &dy);
            float x = hx + dx, y = hy + dy, gz = hz;
            if (!iv::GetGroundZFor3dCoord(x, y, hz + 10.0f, &gz)) gz = hz;
            iv::Ped e = 0;
            iv::CreateChar(4, model, x, y, gz + 0.3f, &e, true);
            if (!iv::DoesCharExist(e)) continue;
            iv::SetCharDefaultComponentVariation(e);
            iv::SetCharHealth(e, 200);
            const uint32_t wep = (arena_.size() % 2 == 0) ? 13u : 9u; // SMG / pistol
            iv::GiveWeaponToChar(e, wep, 250, false);
            iv::SetCurrentCharWeapon(e, wep, true);
            iv::SetCharRelationshipGroup(e, 25); // RG_MISSION_ENEMY, as the co-op reinforcements use
            iv::SetCharRelationship(e, 5, 0);    // hate the player group
            iv::SetCharRelationship(e, 5, 1);    // and the co-op avatar group
            iv::TaskCombat(e, me);
            arena_.push_back(e);
            ++made;
            char b[48];
            std::snprintf(b, sizeof(b), "%s%d%s", ids.empty() ? "" : " ", static_cast<int>(e),
                          IVHooks::Instance().IsPedAmbient(e) ? "(ambient!)" : "");
            ids += b;
        }
        iv::MarkModelAsNoLongerNeeded(model);
        ++arenaTurn_;
        GCIV_LOG("Playtest: arena spawned %u (ids %s)", static_cast<unsigned>(made), ids.c_str());
        char msg[64];
        std::snprintf(msg, sizeof(msg), "Playtest: arena +%u enemies (%u alive)",
                      static_cast<unsigned>(made), static_cast<unsigned>(arena_.size()));
        toast(msg);
    }

    struct PendingJump { float x = 0, y = 0, z = 0; uint32_t startMs = 0; };
    struct AutoDrive { float x = 0, y = 0, z = 0; uint32_t slowSinceMs = 0; };

    // The AI task holds the wheel: hand it back on arrival, when the Host leaves the car,
    // or when the car has been stuck (kerb, wall) for 6 s, so manual driving always works.
    void TickAutoDrive(uint32_t nowMs, const ToastFn& toast) {
        if (!autoDriving_) return;
        iv::Ped me = iv::GetLocalPlayerPed();
        const char* why = nullptr;
        if (!iv::DoesCharExist(me) || !iv::IsCharInAnyCar(me)) {
            why = "Playtest: autodrive ended (left the car).";
        } else {
            float x = 0, y = 0, z = 0, speed = 0;
            iv::GetCharCoordinates(me, &x, &y, &z);
            iv::Vehicle v = 0;
            iv::StoreCarCharIsInNoSave(me, &v);
            if (iv::DoesVehicleExist(v)) iv::GetCarSpeed(v, &speed);
            if (Math::Dist3D(x, y, z, drive_.x, drive_.y, drive_.z) < 15.0f) {
                why = "Playtest: autodrive arrived.";
            } else if (speed < 0.5f) {
                if (drive_.slowSinceMs == 0) drive_.slowSinceMs = nowMs ? nowMs : 1u;
                else if (nowMs - drive_.slowSinceMs > 6000u) why = "Playtest: autodrive stuck - you have the wheel.";
            } else {
                drive_.slowSinceMs = 0;
            }
        }
        if (!why) return;
        if (iv::DoesCharExist(me)) iv::ClearCharTasks(me);
        autoDriving_ = false;
        toast(why);
    }

    // playerBlips: the co-op players' own blips, which are never mission targets.
    static std::vector<policy::PlaytestJumpPolicy::Target> CollectTargets(const std::vector<iv::Blip>& playerBlips) {
        using P = policy::PlaytestJumpPolicy;
        std::vector<P::Target> targets;
        const bool inMission = iv::GetMissionFlag();
        for (uint32_t sprite : policy::MissionBlipPolicy::kSprites) {
            if (!P::IsTarget(sprite, inMission)) continue;
            int guard = 0;
            for (iv::Blip b = iv::GetFirstBlipInfoId(sprite); iv::DoesBlipExist(b) && guard++ < 64;
                 b = iv::GetNextBlipInfoId(sprite)) {
                if (iv::GetBlipInfoIdDisplay(b) == 0) continue;
                if (std::find(playerBlips.begin(), playerBlips.end(), b) != playerBlips.end()) continue;
                Vec3Native pos{};
                iv::GetBlipCoords(b, &pos);
                if (pos.x == 0.0f && pos.y == 0.0f) continue;
                targets.push_back({sprite, pos.x, pos.y, pos.z});
            }
        }
        P::Sort(targets);
        return targets;
    }

    static void WarpLocal(float x, float y, float z) {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;
        iv::RequestCollisionAtPosn(x, y, z);
        if (iv::IsCharInAnyCar(me)) {
            iv::Vehicle v = 0;
            iv::StoreCarCharIsInNoSave(me, &v);
            if (iv::DoesVehicleExist(v)) {
                iv::SetCarCoordinates(v, x, y, z);
                return;
            }
        }
        iv::SetCharCoordinates(me, x, y, z);
    }

    // Collision streams in after the warp; settle on the real ground once it is there.
    void TickJumpGround(uint32_t nowMs) {
        if (jump_.startMs == 0) return;
        if (nowMs - jump_.startMs > 4000u) { jump_.startMs = 0; return; }
        iv::RequestCollisionAtPosn(jump_.x, jump_.y, jump_.z);
        float gz = 0.0f;
        if (nowMs - jump_.startMs > 500u && iv::GetGroundZFor3dCoord(jump_.x, jump_.y, jump_.z + 50.0f, &gz)) {
            WarpLocal(jump_.x, jump_.y, gz + 1.0f);
            jump_.startMs = 0;
            jumpLandedMs_ = nowMs ? nowMs : 1u;
        }
    }

    // Ctrl (the chord key) crouches the Host and the warp can freeze him: stand him up with
    // control on, like F12, so the next test step does not need a manual unfreeze.
    void TickJumpStance(uint32_t nowMs) {
        if (!policy::PlaytestJumpPolicy::InSettleWindow(jump_.startMs, jumpLandedMs_, nowMs)) {
            jumpLandedMs_ = 0;
            return;
        }
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharInAnyCar(me)) return;
        if (iv::IsCharDucking(me)) iv::SetCharDucking(me, false);
        const iv::Player pid = iv::GetPlayerId();
        if (!iv::IsPlayerControlOn(pid)) iv::SetPlayerControl(pid, true);
        iv::SetCameraControlsDisabledWithPlayerControls(false);
        iv::FreezeCharPosition(me, false);
        IVHooks::Instance().ClearPedWaitingForCollision(me);
    }

    void TickCar(uint32_t nowMs, const ToastFn& toast) {
        if (carRequestedMs_ == 0) return;
        if (nowMs - carRequestedMs_ > 5000u) {
            iv::MarkModelAsNoLongerNeeded(carModel_);
            carRequestedMs_ = 0;
            toast("Playtest: car model did not load.");
            return;
        }
        if (!iv::HasModelLoaded(carModel_)) return;
        carRequestedMs_ = 0;

        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharInAnyCar(me)) {
            iv::MarkModelAsNoLongerNeeded(carModel_);
            return;
        }
        float hx = 0, hy = 0, hz = 0, hh = 0;
        iv::GetCharCoordinates(me, &hx, &hy, &hz);
        iv::GetCharHeading(me, &hh);
        float sx = 0, sy = 0, sz = 0, sh = hh;
        float rx = 0, ry = 0, rz = 0, rh = 0;
        if (iv::GetClosestCarNodeWithHeading(hx, hy, hz, &rx, &ry, &rz, &rh) &&
            Math::Dist3D(hx, hy, hz, rx, ry, rz) <= 40.0f) {
            sx = rx; sy = ry; sz = rz + 0.35f; sh = rh;
        } else {
            iv::GetOffsetFromCharInWorldCoords(me, 0.0f, 5.0f, 0.4f, &sx, &sy, &sz);
            float gz = sz;
            if (iv::GetGroundZFor3dCoord(sx, sy, sz + 3.0f, &gz)) sz = gz + 0.35f;
        }

        iv::Vehicle v = 0;
        iv::CreateCar(carModel_, sx, sy, sz, &v, true);
        iv::MarkModelAsNoLongerNeeded(carModel_);
        if (!iv::DoesVehicleExist(v)) {
            toast("Playtest: car spawn failed.");
            return;
        }
        iv::SetCarHeading(v, sh);
        iv::SetCarOnGroundProperly(v);
        iv::WarpCharIntoCar(me, v);
        toast("Playtest: car ready, you are driving.");
    }

    uint32_t    carModel_       = 0;
    uint32_t    carRequestedMs_ = 0;
    size_t      jumpPresses_    = 0;
    bool        autoDriving_    = false;
    AutoDrive   drive_{};
    PendingJump jump_{};
    uint32_t    jumpLandedMs_   = 0;
    std::vector<PendingShot> shots_;
    std::vector<iv::Ped>     arena_;
    size_t                   arenaWant_     = 0;
    size_t                   arenaModelIdx_ = 0;
    size_t                   arenaTurn_     = 0;
    uint32_t                 arenaReqMs_    = 0;
};

} // namespace gciv

#endif // GCIV_PLAYTEST
