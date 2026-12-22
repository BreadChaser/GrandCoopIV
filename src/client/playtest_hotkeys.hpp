#pragma once
// Playtest-only Host hotkeys for the private rig (tools/playtest). Compiled only with
// -DGCIV_PLAYTEST; release builds never contain this code.
#ifdef GCIV_PLAYTEST

#include "iv_natives.hpp"
#include "script_attack_orders.hpp"
#include "script_route.hpp"
#include "world_env_helpers.hpp"
#include "iv_hooks.hpp"
#include "playtest_script_launch.hpp"
#include "../shared/mission_warp_policy.hpp"
#include "../shared/playtest_aim_policy.hpp"
#include "../shared/playtest_jump_policy.hpp"
#include "../shared/playtest_drive_policy.hpp"
#include "../shared/playtest_script_policy.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <functional>
#include <string>
#include <unordered_map>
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
        std::ifstream wish(Logger::Instance().GetAsiDir() + "playtest-car.txt"); // a model name, e.g. pcj
        std::string name;
        if (wish >> name) carModel_ = iv::Joaat(name.c_str());
        iv::RequestModel(carModel_);
        carRequestedMs_ = nowMs ? nowMs : 1u;
        toast("Playtest: spawning car...");
    }

    // Any Ctrl chord: its Ctrl crouches the Host, so stand him up again for a moment afterwards.
    // (A real jump overrides this with its own, longer settle that also restores control.)
    void NoteChord(uint32_t nowMs) {
        if (jump_.startMs != 0) return;
        jumpLandedMs_ = policy::PlaytestJumpPolicy::SettleStart(nowMs);
        jumpMoved_ = false;
    }

    // A mission that has the camera is moving Niko itself: a jump then leaves it waiting for ever.
    static bool SceneRuns(const ToastFn& toast) {
        iv::Camera cam = 0;
        iv::GetScriptCam(&cam);
        if (!iv::GetMissionFlag() || !iv::DoesCamExist(cam) || !iv::IsCamActive(cam) || !iv::IsCamPropagating(cam)) return false;
        toast("Playtest: no jump while the mission has the camera.");
        return true;
    }

    // Ctrl+F12: jump to the next story contact or objective blip.
    void JumpToNextMissionBlip(uint32_t nowMs, const ToastFn& toast, const std::vector<iv::Blip>& playerBlips) {
        if (SceneRuns(toast)) return;
        using P = policy::PlaytestJumpPolicy;
        std::vector<P::Target> targets = CollectTargets(playerBlips);
        if (targets.empty()) {
            toast("Playtest: no contact or objective blips.");
            // The chord's Ctrl may have crouched him: restore the stance only, the Host did not move.
            jumpLandedMs_ = P::SettleStart(nowMs);
            jumpMoved_ = false;
            return;
        }
        const size_t i = P::NextIndex(jumpPresses_++, targets.size());
        const P::Target& t = targets[i];
        // Dead centre on contact markers and objectives alike: the mission script's locate check
        // only fires once the Host stands on the exact centre. Contacts also get a heading toward
        // open road, so he does not end up facing a wall.
        jump_ = {t.x, t.y, t.z, P::SettleStart(nowMs)};
        jumpMoved_ = true;
        jumpFaceRoad_ = policy::MissionBlipPolicy::IsContact(t.sprite);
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
        iv::SetCharHealth(me, 200u);
        iv::AddArmourToChar(me, 100u);
        iv::SetCharInvincible(me, true);
        uint32_t seconds = 6; // playtest-safe.txt: another number, for a tester who cannot press the key in time
        std::ifstream wish(Logger::Instance().GetAsiDir() + "playtest-safe.txt");
        if (!(wish >> seconds) || seconds < 6u || seconds > 120u) seconds = 6;
        safeUntilMs_ = GetTickCount() + seconds * 1000u;
        // Story buddies too: the rig leaves Jacob alone among gunmen a player would shoot first.
        std::vector<iv::Ped> all;
        iv::GetAllPedHandles(all);
        for (iv::Ped p : all) {
            if (!iv::DoesCharExist(p) || iv::IsCharDead(p) || !FactsFor(p, 0).buddyModel) continue;
            iv::SetCharHealth(p, 200u);
            iv::AddArmourToChar(p, 100u);
        }
        iv::ClearWantedLevel(iv::GetPlayerId());   // the rig stands still: any star ends in an arrest
        if (iv::IsCharInAnyCar(me)) { // his car too, but it keeps its dents
            iv::Vehicle own = 0;
            iv::StoreCarCharIsInNoSave(me, &own);
            if (iv::DoesVehicleExist(own) && !iv::IsCarDead(own)) {
                iv::SetCarHealth(own, 1000);
                iv::SetEngineHealth(own, 1000.0f);
                iv::SetPetrolTankHealth(own, 1000.0f);
                iv::ExtinguishCarFire(own);
                for (uint32_t wheel : policy::VehicleDamageMask::kWheelIndices) iv::FixCarTyre(own, wheel);
            }
        }
        toast("Playtest: SMG given.");
    }

    static constexpr uint8_t kEnemyBlipColour = 1;   // red
    uint32_t safeUntilMs_ = 0;                       // Ctrl+F5 keeps the test player alive this long

    static bool MarkedEnemy(iv::Ped p, const WorldStatePayload& ws) {
        float x = 0, y = 0, z = 0;
        iv::GetCharCoordinates(p, &x, &y, &z);
        for (uint8_t b = 0; b < std::min<uint8_t>(ws.blipCount, MAX_SYNCED_BLIPS); ++b) {
            const auto& blip = ws.blips[b];
            if (blip.isMission && blip.color == kEnemyBlipColour && std::hypot(x - blip.x, y - blip.y) < 15.0f) return true;
        }
        return false;
    }

    // Ctrl+F4: either role, on foot. Face the nearest visible living ped (not a co-op player),
    // arm the player if he has no gun, and fire up to 3 real bullets at its head bone, so the game's own damage path runs and the Partner-kill sync gets tested.
    // isReplica: Partner only, true for a synced copy of a Host ped; those are preferred over
    // local ambient peds (ambient peds are not shared, so a kill on one proves nothing).
    // Friendlies (the player's group, story buddies, idle scripted peds) are never shot, and peds
    // already fighting are preferred.
    void AimShot(uint32_t nowMs, const ToastFn& toast, const std::vector<iv::Ped>& remotePeds,
                 const std::function<bool(iv::Ped)>& isReplica,
                 const std::function<uint32_t(iv::Ped)>& replicaLastCombatMs, const WorldStatePayload& ws) {
        using P = policy::PlaytestAimPolicy;
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me)) {
            GCIV_LOG("Playtest: aimshot no target");
            return;
        }
        // The LOCAL player, whichever role. Only a player actually seated counts: IsCharInAnyCar is
        // also true while getting in or out, and FIRE_PED_WEAPON does nothing from a seat.
        if (iv::IsCharSittingInAnyCar(me)) {
            GCIV_LOG("Playtest: aimshot no target (local player sits in a car)");
            toast("Playtest: aimshot needs you on foot.");
            return;
        }
        float mx = 0, my = 0, mz = 0, mh = 0;
        iv::GetCharCoordinates(me, &mx, &my, &mz);
        iv::GetCharHeading(me, &mh);
        std::vector<iv::Ped> all;
        iv::GetAllPedHandles(all);
        std::vector<P::Candidate> cands;
        int blocked = 0, friendly = 0;
        uint32_t group = 0;
        iv::GetPlayerGroup(iv::GetPlayerId(), &group);
        for (iv::Ped p : all) {
            if (p == me || iv::IsCharDead(p)) continue;
            if (std::find(remotePeds.begin(), remotePeds.end(), p) != remotePeds.end()) continue;
            if (IsSetAside(p, nowMs)) continue;
            const bool replica = isReplica && isReplica(p);
            P::PedFacts facts = FactsFor(p, group);
            // A replica's own AI is quiet: whether it fights is what the Host reported.
            if (replica) facts.inCombat = replicaLastCombatMs && P::FoughtRecently(replicaLastCombatMs(p), nowMs);
            else facts.inCombat = facts.inCombat || P::FoughtRecently(LastCombat(p), nowMs);
            if (P::IsFriendly(facts)) { ++friendly; continue; } // Jacob and anyone else on our side
            if (!replica && iv::IsCharSittingInAnyCar(p) && !P::IsFriendly(facts) && MarkedEnemy(p, ws)) {
                // A dealer driving off outruns the rig for good: put him on the street, then shoot.
                float ex = 0, ey = 0, ez = 0;
                iv::GetCharCoordinates(p, &ex, &ey, &ez);
                iv::WarpCharFromCarToCoord(p, ex + 2.5f, ey, ez - 0.5f);
                GCIV_LOG("Playtest: marked enemy taken out of his car");
            }
            if (!P::Targetable(iv::IsCharSittingInAnyCar(p), facts)) continue;
            if (!iv::HasCharSpottedChar(me, p)) { ++blocked; continue; } // behind a wall / out of sight
            float x = 0, y = 0, z = 0;
            iv::GetCharCoordinates(p, &x, &y, &z);
            P::Candidate c{p, x, y, z, replica};
            c.fighting = facts.inCombat;
            for (uint8_t b = 0; b < std::min<uint8_t>(ws.blipCount, MAX_SYNCED_BLIPS); ++b) {
                const auto& blip = ws.blips[b];
                c.marked |= blip.isMission && policy::MissionWarpPolicy::IsMarked(x, y, z, blip.x, blip.y, blip.z);
            }
            cands.push_back(c);
        }
        // With an enemy marked anywhere, bystanders who got angry are only a waste of time (and police).
        bool enemyMarked = false;
        for (uint8_t b = 0; b < std::min<uint8_t>(ws.blipCount, MAX_SYNCED_BLIPS); ++b) {
            enemyMarked |= ws.blips[b].isMission && ws.blips[b].color == kEnemyBlipColour;
        }
        if (enemyMarked) {
            cands.erase(std::remove_if(cands.begin(), cands.end(), [](const P::Candidate& c) { return !c.marked; }), cands.end());
        }
        const int idx = P::Choose(mx, my, mz, mh, cands);
        if (idx < 0) {
            GCIV_LOG("Playtest: aimshot no target (%d ped(s) without line of sight, %d friendly skipped)", blocked, friendly);
            toast("Playtest: aimshot found no visible ped within 40 m.");
            return;
        }
        const P::Candidate& t = cands[static_cast<size_t>(idx)];
        uint32_t hp = 0;
        iv::GetCharHealth(t.handle, &hp);
        const float dist = Math::Dist3D(mx, my, mz, t.x, t.y, t.z);
        iv::SetCharHeading(me, P::HeadingTo(mx, my, t.x, t.y));
        uint32_t wep = 0, ammo = 0;
        iv::GetCurrentCharWeapon(me, &wep);
        iv::GetAmmoInCharWeapon(me, wep, &ammo);
        if (P::NeedsGun(wep, ammo)) { // unarmed, melee or empty (e.g. after a respawn): shots would do nothing
            iv::GiveWeaponToChar(me, 13u, 240u, false);
            iv::SetCurrentCharWeapon(me, 13u, true);
            wep = 13u;
            ammo = 240u;
        }
        FireAt(me, t.handle);
        uint32_t tModel = 0;
        iv::GetCharModel(t.handle, &tModel);
        GCIV_LOG("Playtest: aimshot ped %d model=0x%08X dist %.1f hp %u%s%s weapon=%u ammo=%u (%d friendly skipped)",
                 static_cast<int>(t.handle), tModel, dist, hp, t.replica ? " replica" : "",
                 t.marked ? " OBJECTIVE" : t.fighting ? " fighting" : "", wep, ammo, friendly);
        shots_.push_back({t.handle, hp, nowMs ? nowMs : 1u, 1});
        char msg[96];
        std::snprintf(msg, sizeof(msg), "Playtest: aimshot ped %d (%.0f m)", static_cast<int>(t.handle), dist);
        toast(msg);
    }

    // Everything the rig can cheaply learn about whose side a ped is on (see PlaytestAimPolicy).
    static policy::PlaytestAimPolicy::PedFacts FactsFor(iv::Ped p, uint32_t playerGroup) {
        policy::PlaytestAimPolicy::PedFacts f;
        f.inPlayerGroup = iv::IsGroupMember(p, playerGroup);
        f.inCombat = iv::IsPedInCombat(p);
        uint32_t model = 0;
        iv::GetCharModel(p, &model);
        for (const char* name : {"M_Y_COP", "M_M_FATCOP_01", "M_Y_STROOPER", "M_Y_SWAT", "M_M_FBI", "M_Y_COP_TRAFFIC"}) {
            if (model == iv::Joaat(name)) f.police = true;
        }
        for (const char* name : kBuddyModels) {
            if (model == iv::Joaat(name)) { f.buddyModel = true; break; }
        }
        return f;
    }

    // Ctrl+F6: the game's own AI drives the Host's car to the first objective blip on real
    // roads, so drive legs count for the mission script and vehicle sync gets a real drive.
    // Not in a car yet: the Host is first tasked into the nearest car as driver, then it starts.
    // Press again to take the wheel back.
    void ToggleAutoDrive(uint32_t nowMs, const ToastFn& toast, const std::vector<iv::Blip>& playerBlips) {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;
        if (autoDriving_ || enterWanted_) {
            iv::ClearCharTasks(me);
            autoDriving_ = false;
            enterWanted_ = false;
            toast("Playtest: autodrive off.");
            return;
        }
        std::vector<policy::PlaytestJumpPolicy::Target> targets = CollectTargets(playerBlips);
        if (targets.empty() || policy::MissionBlipPolicy::IsContact(targets[0].sprite)) {
            toast("Playtest: no objective blip to drive to.");
            return;
        }
        const auto& t = targets[0];
        drive_ = {t.x, t.y, t.z, 0u};
        if (SeatedAsDriver(me)) {
            StartDrive(nowMs, toast, t.sprite);
            return;
        }
        const iv::Vehicle v = NearestCar(me);
        if (v == 0) {
            toast("Playtest: autodrive found no car within 40 m.");
            return;
        }
        iv::TaskEnterCarAsDriver(me, v, policy::PlaytestDrivePolicy::kEnterTimeoutMs);
        enterWanted_ = true;
        enterMs_ = nowMs ? nowMs : 1u;
        enterSprite_ = t.sprite;
        toast("Playtest: autodrive entering the nearest car...");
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

    // Ctrl+F2 (Host): start the story mission script named in playtest-script.txt next to the
    // plugin (e.g. "brucie1"), so a scene can be tested without playing up to it.
    void StartMissionScript(uint32_t nowMs, const ToastFn& toast) {
        using P = policy::PlaytestScriptPolicy;
        if (!PlaytestScriptLaunch::Instance().Ready()) { toast("Playtest: script launch hook missing"); return; }
        if (!scriptName_.empty() || PlaytestScriptLaunch::Instance().Pending()) {
            toast("Playtest: still starting a script");
            return;
        }
        std::ifstream in(Logger::Instance().GetAsiDir() + "playtest-script.txt");
        std::stringstream text;
        text << in.rdbuf();
        const std::string name = P::ParseName(text.str());
        if (name.empty()) { toast("Playtest: put a script name in plugins/playtest-script.txt"); return; }
        if (iv::GetNumberOfInstancesOfStreamedScript(name.c_str()) > 0) {
            toast("Playtest: script " + name + " is already running");
            return;
        }
        scriptName_ = name;
        scriptReqMs_ = nowMs ? nowMs : 1u;
        iv::RequestScript(scriptName_.c_str());
        GCIV_LOG("Playtest: requesting script %s", scriptName_.c_str());
        toast("Playtest: loading script " + scriptName_);
    }

    // Ctrl+F1 (either role): plain teleport to the "x y z" in playtest-goto.txt, as a mission script
    // would do it (no room binding), to test interiors and regroups anywhere on the map.
    // In a car on the Host it uses the real vehicle warp (warpCar), to test landings.
    template <class WarpCar>
    void GoTo(uint32_t nowMs, const ToastFn& toast, const WarpCar& warpCar) {
        if (SceneRuns(toast)) return;
        std::ifstream in(Logger::Instance().GetAsiDir() + "playtest-goto.txt");
        std::stringstream text;
        text << in.rdbuf();
        float x = 0, y = 0, z = 0;
        if (!policy::PlaytestScriptPolicy::ParseCoords(text.str(), x, y, z)) {
            toast("Playtest: put \"x y z\" in plugins/playtest-goto.txt");
            return;
        }
        if (warpCar(x, y, z)) {
            GCIV_LOG("Playtest: car warp to (%.1f, %.1f, %.1f)", x, y, z);
            return;
        }
        WarpLocal(x, y, z);
        jumpLandedMs_ = policy::PlaytestJumpPolicy::SettleStart(nowMs);
        jumpMoved_ = true;
        roomTraceUntilMs_ = nowMs + 10000u;
        GCIV_LOG("Playtest: goto (%.1f, %.1f, %.1f)", x, y, z);
    }

    // Indoors, every 10 s: everybody within 15 m, passer-by (A) or created by a script (S).
    static void TraceRoomPeople(uint32_t nowMs) {
        static uint32_t traceMs = 0;
        if (nowMs - traceMs < 10000u) return;
        traceMs = nowMs;
        const iv::Ped me = iv::GetLocalPlayerPed();
        uint32_t room = 0;
        if (!iv::DoesCharExist(me)) return;
        iv::GetInteriorFromChar(me, &room);
        if (room == 0) return;
        float x = 0, y = 0, z = 0;
        iv::GetCharCoordinates(me, &x, &y, &z);
        std::vector<iv::Ped> all;
        iv::GetAllPedHandles(all);
        for (iv::Ped p : all) {
            float px = 0, py = 0, pz = 0;
            if (p == me || !iv::DoesCharExist(p)) continue;
            iv::GetCharCoordinates(p, &px, &py, &pz);
            if (Math::Dist3D(x, y, z, px, py, pz) > 15.0f) continue;
            uint32_t model = 0;
            iv::GetCharModel(p, &model);
            GCIV_LOG("RoomPeople: ped %d %s model %08X at %.1f %.1f %.1f sit %d scenario %d attractor %d", p,
                     IVHooks::Instance().IsPedAmbient(p) ? "A" : "S", model, px, py, pz, iv::Call<bool>(0x064621F1u, p) ? 1 : 0,
                     iv::Call<bool>(0x64BD4664u, p) ? 1 : 0, iv::Call<bool>(0x60B26D74u, p) ? 1 : 0);
        }
    }

    // Log where the local player is and which room he is bound to, for 10 s after Ctrl+F1 / F11.
    void TraceRoom(uint32_t nowMs) { roomTraceUntilMs_ = nowMs + 10000u; }

    void Tick(uint32_t nowMs, const ToastFn& toast) {
        TickRoomTrace(nowMs);
        TraceHurt();
        TraceRoomPeople(nowMs);
        TracePeds(nowMs);
        SampleCombat(nowMs);
        TickAimResults(nowMs);
        TickArena(nowMs, toast);
        TickCar(nowMs, toast);
        TickJumpGround(nowMs);
        TickJumpStance(nowMs);
        TickAutoEnter(nowMs, toast);
        if (safeUntilMs_ && policy::TimeDiffMs(nowMs, safeUntilMs_) >= 0) {
            safeUntilMs_ = 0;
            iv::SetCharInvincible(iv::GetLocalPlayerPed(), false);
        }
        TickAutoDrive(nowMs, toast);
        TickScript(nowMs, toast);
    }

    static iv::Vehicle NearestCar(iv::Ped me) {
        float mx = 0, my = 0, mz = 0;
        iv::GetCharCoordinates(me, &mx, &my, &mz);
        std::vector<iv::Vehicle> vehs;
        iv::GetAllVehicleHandles(vehs);
        iv::Vehicle best = 0;
        float bestD = 40.0f;
        for (iv::Vehicle v : vehs) {
            if (!iv::DoesVehicleExist(v) || iv::IsCarDead(v)) continue;
            iv::Ped d = 0;
            iv::GetDriverOfCar(v, &d);
            if (d != 0 && iv::DoesCharExist(d)) continue; // taken
            float x = 0, y = 0, z = 0;
            iv::GetCarCoordinates(v, &x, &y, &z);
            const float dist = Math::Dist3D(mx, my, mz, x, y, z);
            if (dist < bestD) { bestD = dist; best = v; }
        }
        return best;
    }

private:
    // The ped pool is small and scripts crash when it is full: who is in the world when it gets crowded.
    void TracePeds(uint32_t nowMs) {
        if (nowMs - pedsMs_ < 500u) return;
        pedsMs_ = nowMs;
        std::vector<iv::Ped> all;
        iv::GetAllPedHandles(all);
        if (all.size() < 60 || (all.size() < pedsLogged_ + 10 && all.size() + 10 > pedsLogged_)) {
            if (all.size() < 50) pedsLogged_ = 0;
            return;
        }
        pedsLogged_ = all.size();
        const iv::Ped me = iv::GetLocalPlayerPed();
        float mx = 0, my = 0, mz = 0;
        iv::GetCharCoordinates(me, &mx, &my, &mz);
        int ambient = 0, inCar = 0, dead = 0, near20 = 0, near60 = 0, indoors = 0;
        std::unordered_map<uint32_t, int> models;
        std::unordered_map<std::string, int> types;
        for (iv::Ped p : all) {
            float x = 0, y = 0, z = 0;
            uint32_t model = 0, interior = 0;
            iv::GetCharCoordinates(p, &x, &y, &z);
            iv::GetCharModel(p, &model);
            iv::GetInteriorFromChar(p, &interior);
            ambient += IVHooks::Instance().IsPedAmbient(p);
            inCar += iv::IsCharInAnyCar(p);
            dead += iv::IsCharDead(p);
            indoors += interior != 0;
            const float d = Math::Dist3D(mx, my, mz, x, y, z);
            near20 += d < 20.0f;
            near60 += d < 60.0f;
            ++models[model];
            uint32_t type = 0;
            iv::GetPedType(p, &type);
            ++types[std::to_string(type) + (FactsFor(p, 0).police ? " police" : "")];
        }
        std::string top;
        for (const auto& m : models) {
            if (m.second < 5) continue;
            char b[24];
            std::snprintf(b, sizeof(b), " %08X=%d", m.first, m.second);
            top += b;
        }
        for (const auto& t : types) top += " [type " + t.first + "]=" + std::to_string(t.second);
        GCIV_LOG("Playtest: %u peds, ambient %d in cars %d dead %d indoors %d within 20 m %d, 60 m %d, me at (%.0f, %.0f, %.0f), models%s",
                 static_cast<unsigned>(all.size()), ambient, inCar, dead, indoors, near20, near60, mx, my, mz, top.c_str());
    }

    // One line for every loss of health or armour of the local player.
    void TraceHurt() {
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;
        uint32_t hp = 0, armour = 0;
        iv::GetCharHealth(me, &hp);
        iv::GetCharArmour(me, &armour);
        if (hp < hurtHp_ || armour < hurtArmour_) {
            GCIV_LOG("Playtest: hurt, health %u->%u armour %u->%u", hurtHp_, hp, hurtArmour_, armour);
        }
        hurtHp_ = hp;
        hurtArmour_ = armour;
    }

    void TickRoomTrace(uint32_t nowMs) {
        if (!roomTraceUntilMs_ || nowMs - roomTraceMs_ < 500u) return;
        if (static_cast<int32_t>(nowMs - roomTraceUntilMs_) >= 0) { roomTraceUntilMs_ = 0; return; }
        roomTraceMs_ = nowMs;
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;
        float x = 0, y = 0, z = 0;
        uint32_t bound = 0, here = 0;
        iv::GetCharCoordinates(me, &x, &y, &z);
        iv::GetInteriorFromChar(me, &bound);
        iv::GetInteriorAtCoords(x, y, z, &here);
        GCIV_LOG("Playtest: room at (%.1f, %.1f, %.1f) interior here=%u bound=%u key=0x%08X",
                 x, y, z, here, bound, iv::GetCharRoomKey(me));
    }

    uint32_t roomTraceUntilMs_ = 0, roomTraceMs_ = 0;

    void TickScript(uint32_t nowMs, const ToastFn& toast) {
        if (scriptName_.empty()) return;
        const char* name = scriptName_.c_str();
        if (iv::HasScriptLoaded(name)) {
            PlaytestScriptLaunch::Instance().Queue(scriptName_);
            toast("Playtest: starting " + scriptName_);
        } else if (policy::PlaytestScriptPolicy::TimedOut(scriptReqMs_, nowMs)) {
            iv::MarkScriptAsNoLongerNeeded(name);
            GCIV_LOG("Playtest: script %s did not load", name);
            toast("Playtest: no script named " + scriptName_);
        } else {
            return;
        }
        scriptName_.clear();
        scriptReqMs_ = 0;
    }

    // Remember which scripted peds were in combat lately (4 Hz): enemies in cover flicker out of it.
    void SampleCombat(uint32_t nowMs) {
        if (nowMs - lastCombatSampleMs_ < 250u) return;
        lastCombatSampleMs_ = nowMs;
        std::vector<iv::Ped> all;
        iv::GetAllPedHandles(all);
        const uint32_t stamp = nowMs ? nowMs : 1u;
        std::unordered_map<iv::Ped, uint32_t> next;
        for (iv::Ped p : all) {
            if (IVHooks::Instance().IsPedAmbient(p) || iv::IsCharDead(p)) continue;
            auto it = lastCombat_.find(p);
            uint32_t t = it != lastCombat_.end() ? it->second : 0u;
            if (iv::IsPedInCombat(p)) t = stamp;
            if (t) next[p] = t;
        }
        lastCombat_.swap(next);
    }
    uint32_t LastCombat(iv::Ped p) const {
        auto it = lastCombat_.find(p);
        return it == lastCombat_.end() ? 0u : it->second;
    }
    uint32_t lastCombatSampleMs_ = 0;
    std::unordered_map<iv::Ped, uint32_t> lastCombat_;

    struct SetAside { iv::Ped ped; uint32_t untilMs; };
    std::vector<SetAside> setAside_;
    bool IsSetAside(iv::Ped p, uint32_t nowMs) {
        setAside_.erase(std::remove_if(setAside_.begin(), setAside_.end(),
            [nowMs](const SetAside& a) { return static_cast<int32_t>(nowMs - a.untilMs) >= 0; }), setAside_.end());
        for (const auto& a : setAside_) if (a.ped == p) return true;
        return false;
    }
    struct PendingShot { iv::Ped ped; uint32_t hpBefore; uint32_t shotMs; int fired; };

    // Head position of a ped (bone), else chest height above its coordinates.
    static void AimPoint(iv::Ped target, float* x, float* y, float* z) {
        iv::GetCharCoordinates(target, x, y, z);
        Vec3Native b{};
        iv::GetPedBonePosition(target, kBoneHead, 0.0f, 0.0f, 0.0f, &b);
        if (std::fabs(b.x - *x) < 1.0f && std::fabs(b.y - *y) < 1.0f && b.z > *z && b.z < *z + 1.2f) {
            *x = b.x; *y = b.y; *z = b.z;
        } else {
            *z += 0.3f;
        }
    }

    // Face the target and fire the player's own weapon at its head, so the hit is owned by the
    // local player (the Partner hit capture needs HasCharBeenDamagedByChar(target, localPed)).
    static void FireAt(iv::Ped me, iv::Ped target) {
        float mx = 0, my = 0, mz = 0, x = 0, y = 0, z = 0;
        iv::GetCharCoordinates(me, &mx, &my, &mz);
        AimPoint(target, &x, &y, &z);
        iv::SetCharHeading(me, policy::PlaytestAimPolicy::HeadingTo(mx, my, x, y));
        iv::FirePedWeapon(me, x, y, z);
    }
    // Story characters who fight beside the players in missions: never rig targets.
    static constexpr const char* kBuddyModels[] = {"ig_lilJacob", "ig_roman", "ig_brucie", "ig_packie", "ig_kate",
                                                   "ig_mallorie", "ig_michelle", "ig_bernie", "ig_vlad"};
    static constexpr uint32_t kBoneHead = 1205; // GTA IV BONE_HEAD (probed in the rig: ~0.66 m above the ped origin)
    static constexpr const char* kArenaModels[] = {"m_y_gmaf_hi_01", "m_y_gru2_lo_01", "m_y_gtri_lo_01", "m_m_business_02"};
    static constexpr size_t kArenaModelCount = sizeof(kArenaModels) / sizeof(kArenaModels[0]);

    // Keep firing (up to 3 shots) while the target is unhurt; about 0.6 s after the last shot,
    // log what happened to the target (a missing ped counts as dead).
    void TickAimResults(uint32_t nowMs) {
        using P = policy::PlaytestAimPolicy;
        for (size_t i = 0; i < shots_.size();) {
            PendingShot& s = shots_[i];
            uint32_t after = 0;
            bool dead = true;
            if (iv::DoesCharExist(s.ped)) {
                iv::GetCharHealth(s.ped, &after);
                dead = iv::IsCharDead(s.ped);
            }
            const iv::Ped me = iv::GetLocalPlayerPed();
            if (P::NeedsAnotherShot(s.fired, s.hpBefore, after, dead, s.shotMs, nowMs) && iv::DoesCharExist(me)) {
                FireAt(me, s.ped);
                ++s.fired;
                s.shotMs = nowMs ? nowMs : 1u;
                ++i;
                continue;
            }
            if (!P::ResultDue(s.shotMs, nowMs)) { ++i; continue; }
            if (P::BurstWasUseless(s.fired, s.hpBefore, after, dead)) setAside_.push_back({s.ped, nowMs + P::kSetAsideMs});
            GCIV_LOG("Playtest: aimshot result ped %d hp %u->%u dead=%d shots=%d", static_cast<int>(s.ped),
                     s.hpBefore, after, dead ? 1 : 0, s.fired);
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
            ScriptAttackOrders::Instance().Note(e);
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

    static bool SeatedAsDriver(iv::Ped me) {
        if (!iv::IsCharInAnyCar(me)) return false;
        iv::Vehicle v = 0;
        iv::StoreCarCharIsInNoSave(me, &v);
        if (!iv::DoesVehicleExist(v)) return false;
        iv::Ped d = 0;
        iv::GetDriverOfCar(v, &d);
        return d == me;
    }

    void StartDrive(uint32_t nowMs, const ToastFn& toast, uint32_t sprite) {
        iv::Ped me = iv::GetLocalPlayerPed();
        iv::Vehicle v = 0;
        iv::StoreCarCharIsInNoSave(me, &v);
        iv::TaskCarDriveToCoord(me, v, drive_.x, drive_.y, drive_.z, 16.0f, 4u, 6.0f);
        autoDriving_ = true;
        driveStartMs_ = nowMs ? nowMs : 1u;
        driveAbsentMs_ = 0;
        enterWanted_ = false;
        char msg[96];
        std::snprintf(msg, sizeof(msg), "Playtest: autodrive to sprite %u (%.0f, %.0f)", sprite, drive_.x, drive_.y);
        toast(msg);
    }

    // Wait for the Host to be in the driver seat, then start the drive.
    void TickAutoEnter(uint32_t nowMs, const ToastFn& toast) {
        if (!enterWanted_) return;
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) { enterWanted_ = false; return; }
        if (SeatedAsDriver(me)) { StartDrive(nowMs, toast, enterSprite_); return; }
        if (nowMs - enterMs_ > policy::PlaytestDrivePolicy::kEnterTimeoutMs) {
            enterWanted_ = false;
            iv::ClearCharTasks(me);
            toast("Playtest: autodrive could not enter the car.");
        }
    }

    // The AI task holds the wheel: hand it back on arrival, when the Host leaves the car,
    // or when the car has been stuck (kerb, wall) for 6 s, so manual driving always works.
    void TickAutoDrive(uint32_t nowMs, const ToastFn& toast) {
        if (!autoDriving_) return;
        iv::Ped me = iv::GetLocalPlayerPed();
        const char* why = nullptr;
        const bool seated = iv::DoesCharExist(me) && SeatedAsDriver(me);
        if (!iv::DoesCharExist(me) ||
            policy::PlaytestDrivePolicy::LeftCar(driveStartMs_, nowMs, seated, &driveAbsentMs_)) {
            why = "Playtest: autodrive ended (left the car).";
        } else if (!seated) {
            return; // still getting in / flicker: wait out the grace period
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
        if (const iv::Blip b = ScriptRoute::Instance().Marker()) { // the mission's own route comes first
            Vec3Native pos{};
            iv::GetBlipCoords(b, &pos);
            targets.insert(targets.begin(), {iv::GetBlipSprite(b), pos.x, pos.y, pos.z});
        }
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
        if (nowMs - jump_.startMs > 500u && 
            ((iv::GetGroundZFor3dCoord(jump_.x, jump_.y, jump_.z + 1.5f, &gz) && jump_.z - gz < 5.0f) ||   // the blip's own floor
             iv::GetGroundZFor3dCoord(jump_.x, jump_.y, jump_.z + 50.0f, &gz))) {
            WarpLocal(jump_.x, jump_.y, gz + 1.0f);
            if (jumpFaceRoad_) FaceOpenRoad(jump_.x, jump_.y, gz);
            jump_.startMs = 0;
            jumpLandedMs_ = nowMs ? nowMs : 1u;
        }
    }

    // Turn the Host toward the closest road node (open space), away from the buildings.
    static void FaceOpenRoad(float x, float y, float z) {
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharInAnyCar(me)) return;
        float rx = 0, ry = 0, rz = 0, rh = 0;
        if (iv::GetClosestCarNodeWithHeading(x, y, z, &rx, &ry, &rz, &rh) &&
            Math::Dist3D(x, y, z, rx, ry, rz) <= 40.0f && Math::Dist3D(x, y, 0, rx, ry, 0) > 1.0f) {
            iv::SetCharHeading(me, policy::PlaytestAimPolicy::HeadingTo(x, y, rx, ry));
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
        if (!policy::PlaytestJumpPolicy::RestoresControl(jumpMoved_)) return;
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
    bool        jumpFaceRoad_   = false;
    bool        jumpMoved_      = false;
    bool        autoDriving_    = false;
    bool        enterWanted_    = false;
    uint32_t    enterMs_        = 0;
    uint32_t    enterSprite_    = 0;
    uint32_t    driveStartMs_   = 0;
    uint32_t    driveAbsentMs_  = 0;
    AutoDrive   drive_{};
    PendingJump jump_{};
    uint32_t    hurtHp_ = 0, hurtArmour_ = 0, pedsMs_ = 0;
    size_t      pedsLogged_ = 0;
    uint32_t    jumpLandedMs_   = 0;
    std::vector<PendingShot> shots_;
    std::vector<iv::Ped>     arena_;
    size_t                   arenaWant_     = 0;
    size_t                   arenaModelIdx_ = 0;
    size_t                   arenaTurn_     = 0;
    uint32_t                 arenaReqMs_    = 0;
    std::string              scriptName_;
    uint32_t                 scriptReqMs_   = 0;
};

} // namespace gciv

#endif // GCIV_PLAYTEST
