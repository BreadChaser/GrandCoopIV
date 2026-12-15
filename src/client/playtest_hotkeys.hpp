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
    void AimShot(const ToastFn& toast, const std::vector<iv::Ped>& remotePeds) {
        using P = policy::PlaytestAimPolicy;
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me)) return;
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
            cands.push_back({p, x, y, z});
        }
        const int idx = P::Choose(mx, my, mz, mh, cands);
        if (idx < 0) {
            toast("Playtest: aimshot found no ped within 40 m.");
            return;
        }
        const P::Candidate& t = cands[static_cast<size_t>(idx)];
        uint32_t hp = 0;
        iv::GetCharHealth(t.handle, &hp);
        const float dist = Math::Dist3D(mx, my, mz, t.x, t.y, t.z);
        iv::SetCharHeading(me, P::HeadingTo(mx, my, t.x, t.y));
        // Start 0.6 m toward the target at chest height so the bullet cannot hit the shooter;
        // end at head height (ped coordinates are about waist height).
        const float dx = t.x - mx, dy = t.y - my;
        const float flat = std::sqrt(dx * dx + dy * dy);
        const float ux = flat > 0.01f ? dx / flat : 0.0f, uy = flat > 0.01f ? dy / flat : 1.0f;
        iv::FireSingleBullet(mx + ux * 0.6f, my + uy * 0.6f, mz + 0.3f, t.x, t.y, t.z + 0.6f, 200u);
        GCIV_LOG("Playtest: aimshot ped %d dist %.1f hp %u", static_cast<int>(t.handle), dist, hp);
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

    void Tick(uint32_t nowMs, const ToastFn& toast) {
        TickCar(nowMs, toast);
        TickJumpGround(nowMs);
        TickAutoDrive(nowMs, toast);
    }

private:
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
        }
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
};

} // namespace gciv

#endif // GCIV_PLAYTEST
