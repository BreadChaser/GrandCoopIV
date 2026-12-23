#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "world_sync.hpp"
#include "../shared/cutscene_policy.hpp"
#include "../shared/mission_warp_policy.hpp"
#include "../shared/ride_along_policy.hpp"
#include "../shared/protocol.hpp"
#include "../shared/seat_swap_policy.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace gciv {

class PartnerRide {
public:
    using ToastFn = std::function<void(const std::string&)>;

    void SetToastCallback(ToastFn fn) { toastFn_ = std::move(fn); }

    void Reset() {
        for (const auto& req : pendingWingmanSpawns_) {
            if (req.modelHash != 0) {
                iv::MarkModelAsNoLongerNeeded(req.modelHash);
            }
        }
        pendingWingmanSpawns_.clear();
        pendingSeat_.active = false;
        pendingRide_ = {};
        pendingSwap_ = {};
        deferredPassEntry_  = {};
        lastFullVehHintMs_  = 0;
        lastFullHintNetId_  = 0;
        wingmanReqMs_       = 0;
    }

    // Before the copies of the session go: does he sit in the Host's car?
    void RememberRide(WorldSync& world) {
        const RemotePlayer* host = world.GetHostRemotePlayer();
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (!host || !host->hasState || !(host->state.flags & PF_IN_VEHICLE) || !iv::DoesCharExist(me)) return;
        const iv::Vehicle car = world.GetLocalVehicleByNetId(host->state.vehNetId, false);
        if (car == 0 || !iv::DoesVehicleExist(car) || !policy::RideAlongPolicy::IsTrulySeated(SeatingOf(me, car))) return;
        rideBack_ = {true, car, 0u};
    }
    void ForgetRide() { rideBack_ = {}; }

    // F8 Smart Ride-Along
    void TriggerRideAlong(NetClient& net, WorldSync& world, uint32_t nowMs) {
        if (!net.IsConnected()) {
            Notify("Connect to a server first (press F9).");
            return;
        }
        if (net.IsHost()) {
            Notify("You are the Mission Host. Partners press F8 to ride with you.");
            return;
        }

        const RemotePlayer* host = world.GetHostRemotePlayer();
        if (!host || !host->hasState) {
            Notify("Waiting for Mission Host position...");
            return;
        }

        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me)) {
            Notify("Can't request a ride right now.");
            return;
        }

        float lx = 0, ly = 0, lz = 0;
        iv::GetCharCoordinates(me, &lx, &ly, &lz);
        float distToHost = Math::Dist3D(lx, ly, lz, host->state.posX, host->state.posY, host->state.posZ);

        // 0. If Partner is far from Host (>65m), smoothly regroup to Host (and straight into
        //    Host's car if driving) instead of trying to spawn a Wingman car 250m away!
        if (distToHost > 65.0f) {
            uint32_t hostVehNet = ((host->state.flags & PF_IN_VEHICLE) != 0) ? host->state.vehNetId : 0u;
            int8_t wantSeat = (hostVehNet != 0) ? static_cast<int8_t>(0) : static_cast<int8_t>(-2);
            world.BeginFadeRegroup(host->state.posX, host->state.posY, host->state.posZ, hostVehNet, wantSeat, nowMs);
            Notify(hostVehNet != 0 ? "Warping into Mission Host's ride..." : "Regrouping with Mission Host...");
            return;
        }

        // 1. Host is in a synced vehicle: seat (or re-seat) directly, or wait for its replica.
        const bool hostInVeh = (host->state.flags & PF_IN_VEHICLE) != 0;
        const iv::Vehicle hostVeh = hostInVeh ? world.GetLocalVehicleByNetId(host->state.vehNetId, false) : 0;
        const bool replica = hostVeh != 0 && iv::DoesVehicleExist(hostVeh);
        using Ride = policy::RideAlongPolicy;
        switch (Ride::OnF8(hostInVeh, host->state.vehNetId, replica,
                           replica ? SeatingOf(me, hostVeh) : Ride::Seating{})) {
            case Ride::Press::AlreadyRiding:
                Notify("Already riding with Mission Host!");
                return;
            case Ride::Press::SeatNow:
                if (SeatInHostCar(me, hostVeh, host->state.vehNetId, world)) {
                    Notify("Seated with Mission Host!");
                    return;
                }
                break; // no free seat: fall through to the Wingman request
            case Ride::Press::WaitForCar:
                pendingRide_ = {true, host->state.vehNetId, nowMs, 0u};
                Notify("Mission Host's car is still syncing - joining as soon as it appears...");
                return;
            case Ride::Press::RequestWingman:
                break;
        }

        // 2. Host's vehicle is full (or Host is on foot) -> request synced Wingman car from Host.
        //    The Host drops a second request while one is pending, so say so here instead of
        //    sending it and staying silent.
        if (policy::WingmanRequestPolicy::OnF8(pendingSeat_.active, wingmanReqMs_, nowMs) ==
            policy::WingmanRequestPolicy::Press::AlreadyOnTheWay) {
            Notify("Wingman ride already on the way...");
            return;
        }
        wingmanReqMs_ = (nowMs != 0u) ? nowMs : 1u;
        CoopCmdPayload cmd{};
        cmd.kind           = static_cast<uint8_t>(CoopCmdKind::SpawnWingmanReq);
        cmd.targetPlayerId = net.GetHostPlayerId();
        net.SendReliable(MsgType::CoopCmd, cmd);
        Notify("Requesting synced Wingman ride from Host...");
    }

    // G Key: RageCoopV-style Enter Nearest Passenger Seat (never steals driver seat!)
    void EnterNearestPassengerSeat(NetClient& net, WorldSync& world, uint32_t nowMs) {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me)) return;
        if (iv::IsCharInAnyCar(me)) {
            Notify("Already in a vehicle (use F7 -> Swap Seats).");
            return;
        }

        float lx = 0, ly = 0, lz = 0;
        iv::GetCharCoordinates(me, &lx, &ly, &lz);

        iv::Vehicle bestVeh = 0;
        int bestSeat = -1;
        float bestDist = 11.0f;

        // 1. Prefer any teammate-driven vehicle (Host or Partner) within 14m with an open passenger seat
        if (net.IsConnected()) {
            iv::Vehicle tv = 0;
            uint32_t tNet = 0;
            float tDist = 0.0f;
            if (world.FindNearestTeammateDrivenVehicle(lx, ly, lz, 14.0f, net.IsHost(), tv, tNet, tDist)) {
                int s = world.FindSafePassengerSeat(tv, tNet);
                if (s >= 0) {
                    bestVeh  = tv;
                    bestSeat = s;
                    bestDist = tDist;
                }
            }
        }

        // 2. Otherwise pick closest vehicle in pool with an open passenger seat
        if (bestVeh == 0) {
            std::vector<iv::Vehicle> vehs;
            iv::GetAllVehicleHandles(vehs);
            for (iv::Vehicle v : vehs) {
                if (!iv::DoesVehicleExist(v) || iv::IsCarDead(v)) continue;
                float vx = 0, vy = 0, vz = 0;
                iv::GetCarCoordinates(v, &vx, &vy, &vz);
                float d = Math::Dist3D(lx, ly, lz, vx, vy, vz);
                if (d < bestDist) {
                    int s = world.FindSafePassengerSeat(v, world.GetNetIdForLocalVehicle(v, net.IsHost()));
                    if (s >= 0) {
                        bestVeh  = v;
                        bestSeat = s;
                        bestDist = d;
                    }
                }
            }
        }

        if (bestVeh == 0 || bestSeat < 0) {
            Notify("No open passenger seat nearby.");
            return;
        }

        StartPassengerEntry(me, bestVeh, bestSeat, nowMs, false);
    }

    // Intercept normal Enter Vehicle (F / Enter / Controller Y) when beside a teammate-driven car
    // so players smoothly enter a free passenger seat instead of hitting GTA IV's jack-abort block.
    void TryEnterTeammateVehicleAsPassenger(NetClient& net, WorldSync& world, uint32_t nowMs) {
        if (!net.IsConnected()) return;
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me) || iv::IsCharInAnyCar(me)) return;
        if (!iv::IsPlayerControlOn(iv::GetPlayerId())) return;

        float lx = 0, ly = 0, lz = 0;
        iv::GetCharCoordinates(me, &lx, &ly, &lz);

        iv::Vehicle teamVeh = 0;
        uint32_t teamNetId = 0;
        float teamDist = 0.0f;
        if (!world.FindNearestTeammateDrivenVehicle(
                lx, ly, lz, policy::PassengerEntryPolicy::kAutoPassengerMaxDistM,
                net.IsHost(), teamVeh, teamNetId, teamDist)) {
            return;
        }

        float closestOtherDist = -1.0f;
        std::vector<iv::Vehicle> vehs;
        iv::GetAllVehicleHandles(vehs);
        for (iv::Vehicle v : vehs) {
            if (v == teamVeh || !iv::DoesVehicleExist(v) || iv::IsCarDead(v)) continue;
            float vx = 0, vy = 0, vz = 0;
            iv::GetCarCoordinates(v, &vx, &vy, &vz);
            float d = Math::Dist3D(lx, ly, lz, vx, vy, vz);
            if (closestOtherDist < 0.0f || d < closestOtherDist) closestOtherDist = d;
        }

        const bool bestTarget = policy::PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(
            teamDist, closestOtherDist);
        if (!bestTarget) return;

        // A moving pickup must leave the teammate driving. Only claim the
        // wheel of a stopped story vehicle on a manual entry request.
        if (net.IsHost() && iv::GetMissionFlag() && iv::IsCarAMissionCar(teamVeh)) {
            float speed = -1.f;
            iv::GetCarSpeed(teamVeh, &speed);
            if (policy::MissionSeatPolicy::CanRequestWheel(speed)) {
                MissionVehicleSeats::Instance().RequestHostDriver(me, teamVeh);
                iv::TaskEnterCarAsDriver(me, teamVeh, 5000u);
                return;
            }
        }

        int seat = world.FindSafePassengerSeat(teamVeh, teamNetId);
        if (policy::PassengerEntryPolicy::ShouldRedirectEnterToPassenger(
                true, false, true, false, true, bestTarget, seat >= 0)) {
            StartPassengerEntry(me, teamVeh, seat, nowMs, true);
        } else if (seat < 0 && !net.IsHost() && (nowMs - lastFullVehHintMs_) >= 5000u) {
            lastFullVehHintMs_ = nowMs;
            Notify("Host's vehicle is full - press F8 for a synced Wingman ride");
        }
    }

    // F11 Teleport to Teammate (Partner -> Host, or Host -> Partner)
    void TeleportToHost(NetClient& net, WorldSync& world, uint32_t nowMs) {
        if (!net.IsConnected()) {
            Notify("Not connected to a server.");
            return;
        }
        const RemotePlayer* target = nullptr;
        if (net.IsHost()) {
            for (const auto& kv : world.GetRemotePlayers()) {
                if (kv.second.hasState) { target = &kv.second; break; }
            }
            if (!target) {
                Notify("No co-op teammate connected.");
                return;
            }
        } else {
            target = world.GetHostRemotePlayer();
            if (!target || !target->hasState) {
                Notify("Mission Host position unavailable.");
                return;
            }
        }

        int8_t freeSeat = -2;
        uint32_t vehNet = 0;
        if ((target->state.flags & PF_IN_VEHICLE) != 0 && target->state.vehNetId != 0) {
            vehNet = target->state.vehNetId;
            iv::Vehicle v = world.GetLocalVehicleByNetId(vehNet, net.IsHost());
            if (iv::DoesVehicleExist(v)) {
                int s = world.FindSafePassengerSeat(v, vehNet);
                if (s >= 0) freeSeat = static_cast<int8_t>(s);
            }
        }
        world.BeginFadeRegroup(target->state.posX, target->state.posY, target->state.posZ, vehNet, freeSeat, nowMs);
        Notify(net.IsHost() ? "Warping to teammate..." : "Regrouping with Mission Host...");
    }

    // Heal + Full Armor (All Players when Host, Self when Partner)
    void HealAndArmor(NetClient& net) {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (iv::DoesCharExist(me) && !iv::IsCharDead(me)) {
            iv::SetCharHealth(me, 200);
            uint32_t arm = 0;
            iv::GetCharArmour(me, &arm);
            if (arm < 100u) iv::AddArmourToChar(me, 100u - arm);
        }
        if (net.IsConnected() && net.IsHost()) {
            CoopCmdPayload cmd{};
            cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
            std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:HEAL");
            net.SendReliable(MsgType::CoopCmd, cmd);
            Notify("Healed & armored all co-op players.");
        } else {
            Notify("Health & armor restored.");
        }
    }

    // Repair & Flip Current Vehicle
    void RepairAndFlipVehicle() {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || !iv::IsCharInAnyCar(me)) {
            Notify("Get inside a vehicle to repair it.");
            return;
        }
        iv::Vehicle v = 0;
        iv::StoreCarCharIsInNoSave(me, &v);
        if (!iv::DoesVehicleExist(v)) return;
        iv::FixCar(v);
        iv::SetCarOnGroundProperly(v);
        iv::LockCarDoors(v, 1);
        Notify("Vehicle repaired, uprighted & unlocked.");
    }

    // Companions (group members such as Little Jacob) near the player that are not seated in
    // `ownCar`: warping would leave them behind.
    static int CountFollowersLeftBehind(iv::Ped me, iv::Vehicle ownCar,
                                        const std::vector<iv::Ped>& remotePlayers) {
        using P = policy::MissionWarpPolicy;
        uint32_t group = 0;
        iv::GetPlayerGroup(iv::GetPlayerId(), &group);
        float mx = 0, my = 0, mz = 0;
        iv::GetCharCoordinates(me, &mx, &my, &mz);
        std::vector<iv::Ped> all;
        iv::GetAllPedHandles(all);
        int n = 0;
        for (iv::Ped p : all) {
            if (p == me || !iv::DoesCharExist(p) || iv::IsCharDead(p)) continue;
            if (!iv::IsGroupMember(p, group)) continue;
            const bool remote = std::find(remotePlayers.begin(), remotePlayers.end(), p) != remotePlayers.end();
            const bool inWarpCar = ownCar != 0 && iv::IsCharInCar(p, ownCar);
            float x = 0, y = 0, z = 0;
            iv::GetCharCoordinates(p, &x, &y, &z);
            if (P::IsLeftBehind(remote, inWarpCar, Math::Dist3D(mx, my, mz, x, y, z))) ++n;
        }
        return n;
    }

    // Does a red (enemy) blip sit on a living ped that is neither a player, a follower nor a passer-by?
    static bool BlipMarksEnemy(const SyncedBlipData& blip, iv::Ped me, WorldSync& world) {
        constexpr uint8_t kEnemyRed = 1;   // friends and places are blue or yellow
        if (blip.color != kEnemyRed) return false;
        std::vector<iv::Ped> remotePlayers, all;
        world.CollectRemotePlayerPeds(remotePlayers);
        uint32_t group = 0;
        iv::GetPlayerGroup(iv::GetPlayerId(), &group);
        iv::GetAllPedHandles(all);
        for (iv::Ped p : all) {
            if (p == me || !iv::DoesCharExist(p) || iv::IsCharDead(p) || iv::IsGroupMember(p, group) ||
                IVHooks::Instance().IsPedAmbient(p) ||
                std::find(remotePlayers.begin(), remotePlayers.end(), p) != remotePlayers.end()) continue;
            float x = 0, y = 0, z = 0;
            iv::GetCharCoordinates(p, &x, &y, &z);
            if (policy::MissionWarpPolicy::IsMarked(x, y, z, blip.x, blip.y, blip.z)) return true;
        }
        return false;
    }

    // Warp to active mission objective blip. In a vehicle the whole vehicle (and its passengers)
    // moves to a road node near the objective; a companion that would be left behind refuses it.
    void WarpToMissionObjective(WorldSync& world, bool isHost, uint32_t nowMs) {
        using P = policy::MissionWarpPolicy;
        if (!world.HasWorldState()) {
            Notify("No active mission objective synced.");
            return;
        }
        const auto& ws = world.GetLastWorldState();
        if (ws.blipCount == 0) {
            Notify("No active mission blip right now.");
            return;
        }
        const SyncedBlipData* best = &ws.blips[0];
        for (uint8_t i = 0; i < std::min<uint8_t>(ws.blipCount, MAX_SYNCED_BLIPS); ++i) {
            if (ws.blips[i].isMission) { best = &ws.blips[i]; break; }
        }
        iv::Ped me = iv::GetLocalPlayerPed();
        iv::Vehicle car = 0;
        const bool inCar = iv::DoesCharExist(me) && iv::IsCharInAnyCar(me);
        if (inCar) {
            iv::StoreCarCharIsInNoSave(me, &car);
            if (!iv::DoesVehicleExist(car)) car = 0;
        }
        P::Input in;
        in.isHost = isHost;
        in.inMission = iv::GetMissionFlag();
        in.inVehicle = car != 0;
        if (isHost && in.inMission && iv::DoesCharExist(me)) {
            std::vector<iv::Ped> remotePlayers;
            world.CollectRemotePlayerPeds(remotePlayers);
            in.followersLeftBehind = CountFollowersLeftBehind(me, car, remotePlayers);
        }
        // The spot to go to: the blip, or short of it when it marks an enemy.
        SyncedBlipData spot = *best;
        if (BlipMarksEnemy(*best, me, world)) {
            float mx = 0, my = 0, mz = 0, sx = 0, sy = 0, nx = 0, ny = 0, nz = 0, nh = 0;
            iv::GetCharCoordinates(me, &mx, &my, &mz);
            if (!P::StandOff(best->x, best->y, mx, my, &sx, &sy)) {
                Notify("The objective is an enemy close to you.");
                return;
            }
            if (!iv::GetClosestCarNodeWithHeading(sx, sy, best->z, &nx, &ny, &nz, &nh) ||
                std::hypot(nx - best->x, ny - best->y) < P::kMinStandOffM) {
                Notify("The objective is an enemy - no safe spot to warp to.");
                return;
            }
            spot.x = nx; spot.y = ny; spot.z = nz;
            GCIV_LOG("WarpToMissionObjective: enemy at (%.0f, %.0f), stopping short at (%.0f, %.0f)", best->x, best->y, nx, ny);
        }
        best = &spot;
        switch (P::Decide(in)) {
            case P::Plan::Refuse:
                GCIV_LOG("WarpToMissionObjective refused: %d companion(s) outside the car", in.followersLeftBehind);
                Notify(P::RefuseText());
                return;
            case P::Plan::Vehicle: {
                float nx = 0, ny = 0, nz = 0, nh = 0, dx, dy, dz, hd, carHd = 0;
                bool used = false;
                const bool found = iv::GetClosestCarNodeWithHeading(best->x, best->y, best->z, &nx, &ny, &nz, &nh);
                iv::GetCarHeading(car, &carHd);
                P::Destination(best->x, best->y, best->z, found, nx, ny, nz, nh, carHd, &dx, &dy, &dz, &hd, &used);
                GCIV_LOG("WarpToMissionObjective: vehicle to (%.0f, %.0f, %.0f) node=%d", dx, dy, dz, used ? 1 : 0);
                world.BeginVehicleWarp(dx, dy, dz + 0.5f, hd, nowMs);
#ifdef GCIV_PLAYTEST
                warpTraceUntilMs_ = nowMs + 12000u;
                warpTraceNextMs_ = nowMs;
#endif
                Notify("Warping vehicle to mission objective...");
                return;
            }
            case P::Plan::Foot:
                break;
        }
        world.BeginFadeRegroup(best->x, best->y, best->z + 1.0f, 0, -2, nowMs);
        Notify("Warping to mission objective...");
    }

    // Pull nearest vehicle right in front of local player, repaired & unlocked
    void PullNearestMissionVehicle() {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;
        float lx = 0, ly = 0, lz = 0, hd = 0;
        iv::GetCharCoordinates(me, &lx, &ly, &lz);
        iv::GetCharHeading(me, &hd);

        std::vector<iv::Vehicle> vehs;
        iv::GetAllVehicleHandles(vehs);
        iv::Vehicle best = 0;
        float bestDist = 140.0f;
        for (iv::Vehicle v : vehs) {
            if (!iv::DoesVehicleExist(v) || iv::IsCarDead(v)) continue;
            float vx = 0, vy = 0, vz = 0;
            iv::GetCarCoordinates(v, &vx, &vy, &vz);
            float d = Math::Dist3D(lx, ly, lz, vx, vy, vz);
            if (d < bestDist) { bestDist = d; best = v; }
        }
        if (best == 0) {
            Notify("No nearby vehicle found.");
            return;
        }
        float rad = hd * 0.0174532925f;
        float tx = lx - std::sin(rad) * 4.5f;
        float ty = ly + std::cos(rad) * 4.5f;
        iv::SetCarCoordinates(best, tx, ty, lz + 0.5f);
        iv::SetCarHeading(best, hd);
        iv::FixCar(best);
        iv::SetCarOnGroundProperly(best);
        iv::LockCarDoors(best, 1);
        Notify("Pulled nearest vehicle to you.");
    }

    // Shift+F10 Kill Self (Retry / Skip Mission)
    void KillSelfForRetry() {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (iv::DoesCharExist(me) && !iv::IsCharDead(me)) {
            iv::SetCharHealth(me, 0);
            Notify("Triggered Mission Retry (Kill Self).");
        }
    }

    // Summon All Players to local player's position
    void SummonAllPlayers(NetClient& net, WorldSync& world) {
        if (!net.IsConnected()) {
            Notify("Not connected to a server.");
            return;
        }
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;

        CoopCmdPayload cmd{};
        cmd.kind           = static_cast<uint8_t>(CoopCmdKind::SummonAll);
        cmd.targetPlayerId = 0;
        cmd.seatIndex      = -2;
        iv::GetCharCoordinates(me, &cmd.x, &cmd.y, &cmd.z);

        if (iv::IsCharInAnyCar(me)) {
            iv::Vehicle v = 0;
            iv::StoreCarCharIsInNoSave(me, &v);
            if (iv::DoesVehicleExist(v)) {
                cmd.flag  = 1;
                cmd.netId = world.GetNetIdForLocalVehicle(v, net.IsHost());
                int s = world.FindSafePassengerSeat(v, cmd.netId);
                if (s >= 0) cmd.seatIndex = static_cast<int8_t>(s);
            }
        }
        net.SendReliable(MsgType::CoopCmd, cmd);
        Notify("Summoned all co-op players to your location.");
    }

    // Swap driver <-> passenger seat cleanly
    // An incoming offer runs before Tick in the same frame. Use its frame clock throughout.
    void SwapDriverPassengerSeats(NetClient& net, WorldSync& world, uint32_t nowMs) {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || !iv::IsCharInAnyCar(me)) {
            Notify("Get inside a vehicle to swap seats.");
            return;
        }
        iv::Vehicle v = 0;
        iv::StoreCarCharIsInNoSave(me, &v);
        if (!iv::DoesVehicleExist(v)) return;

        if (!net.IsConnected()) {
            Notify("Connect to your co-op partner to swap seats.");
            return;
        }
        if (pendingSwap_.active) {
            Notify("Seat swap already in progress.");
            return;
        }
        const uint32_t netId = world.GetNetIdForLocalVehicle(v, net.IsHost());
        if (netId == 0 || iv::IsCarDead(v)) {
            Notify("Seat swap needs a synced, working vehicle.");
            return;
        }
        const int localSeat = LocalSeat(v, me);
        const uint32_t peerId = FindSwapPeerId(world, netId, localSeat);
        const RemotePlayer* peer = FindRemotePlayer(world, peerId);
        float carSpeed = 0.0f;
        iv::GetCarSpeed(v, &carSpeed);
        if (!peer || !policy::SeatSwapPolicy::IsPeerOccupancyVerified(
                peer->hasState && nowMs - peer->lastStateMs <= 3000u,
                peer->state.vehNetId == netId && (peer->state.flags & PF_IN_VEHICLE) != 0,
                iv::DoesCharExist(peer->ped), LocalSeat(v, peer->ped) == peer->state.seatIndex) ||
            localSeat == -2 || localSeat == peer->state.seatIndex) {
            Notify("Your co-op partner must be in this vehicle to swap seats.");
            return;
        }
        using Swap = policy::SeatSwapPolicy;
        if (!Swap::CanStart(localSeat, peer->state.seatIndex, std::fabs(carSpeed) <= 1.0f,
                            world.IsCutsceneActive())) {
            Notify("Stop the vehicle and finish the cutscene before swapping seats.");
            return;
        }
        if (localSeat == Swap::Driver) {
            SendSeatSwap(net, peerId, netId, Swap::Offer, localSeat);
            Notify("Offered the driver seat to your partner.");
            return;
        }
        iv::LockCarDoors(v, 1);
        pendingSwap_ = {true, netId, peerId, static_cast<int8_t>(localSeat), nowMs, false, nowMs};
        pendingSwap_.initiator = true;
        pendingSwap_.lastPhase = policy::SeatSwapPolicy::Request;
        pendingSwap_.lastSeat = static_cast<int8_t>(localSeat);
        SendSeatSwap(net, peerId, netId, policy::SeatSwapPolicy::Request, localSeat);
        Notify("Requesting the driver seat from your partner...");
    }

    // F12 Unfreeze Player (emergency recovery)
    void UnfreezePlayer() {
        iv::Player pid = iv::GetPlayerId();
        iv::Ped me = iv::GetLocalPlayerPed();
        iv::SetPlayerControl(pid, true);
        iv::SetCameraControlsDisabledWithPlayerControls(false);
        iv::DoScreenFadeIn(200);
        if (iv::DoesCharExist(me)) {
            iv::FreezeCharPosition(me, false);
            iv::SetCharCollision(me, true);
            iv::SetCharVisible(me, true);
            iv::ClearCharTasksImmediately(me);
            if (iv::IsCharInAnyCar(me)) {
                iv::Vehicle v = 0;
                iv::StoreCarCharIsInNoSave(me, &v);
                if (iv::DoesVehicleExist(v)) {
                    iv::FreezeCarPosition(v, false);
                    iv::SetCarCollision(v, true);
                }
            }
        }
        Notify("Player controls & physics restored.");
    }

    // Handle incoming CoopCmd packets
    void OnCoopCmd(const CoopCmdPayload& cmd, uint32_t senderId, NetClient& net, WorldSync& world, uint32_t nowMs) {
        auto kind = static_cast<CoopCmdKind>(cmd.kind);
        switch (kind) {
            case CoopCmdKind::SpawnWingmanReq: {
                if (!net.IsHost()) return;
                QueueHostWingmanSpawn(senderId, nowMs);
                break;
            }
            case CoopCmdKind::WingmanReady: {
                if (net.IsHost()) return;
                if (cmd.targetPlayerId != 0 && cmd.targetPlayerId != net.GetLocalPlayerId()) return;
                wingmanReqMs_             = 0;
                pendingSeat_.active       = true;
                pendingSeat_.netId        = cmd.netId;
                pendingSeat_.x            = cmd.x;
                pendingSeat_.y            = cmd.y;
                pendingSeat_.z            = cmd.z;
                pendingSeat_.startMs      = nowMs;
                pendingSeat_.lastColReqMs = 0;
                pendingSeat_.warpedNear   = false;
                break;
            }
            case CoopCmdKind::SummonAll: {
                if (senderId == net.GetLocalPlayerId()) return;
                world.BeginFadeRegroup(cmd.x, cmd.y, cmd.z, cmd.flag ? cmd.netId : 0, cmd.seatIndex, nowMs);
                Notify("Regrouping to summoned location...");
                break;
            }
            case CoopCmdKind::HostSwitchRegroup: {
                if (net.IsHost()) return;
                world.BeginFadeRegroup(cmd.x, cmd.y, cmd.z, cmd.flag ? cmd.netId : 0, cmd.seatIndex, nowMs);
                Notify("Regrouping with Mission Host...");
                break;
            }
            case CoopCmdKind::SwapSeatsReq:
                HandleSeatSwap(cmd, senderId, net, world, nowMs);
                break;
            case CoopCmdKind::NotifyToast: {
                char msg[65] = {};
                std::memcpy(msg, cmd.text, 64);
                if (std::strncmp(msg, "@SYS:", 5) == 0) {
                    uint32_t roomKey = 0;
                    if (policy::RoomSharePolicy::Parse(msg + 5, roomKey)) {
                        world.OnRemoteRoom(senderId, roomKey);
                        break;
                    }
                    world.OnSysSyncCmd(msg + 5, cmd, net.IsHost());
                    break;
                }
                if (msg[0] != '\0') Notify(msg);
                break;
            }
            case CoopCmdKind::ExplosionSync:
            case CoopCmdKind::ClearWanted:
            case CoopCmdKind::RadioSync: {
                world.OnCoopCmdExt(cmd, senderId, net, nowMs);
                break;
            }
            default:
                break;
        }
    }

    // Per-tick processing for async Wingman spawn (Host), Wingman seating (Partner), and full-car help toast
    void Tick(uint32_t nowMs, NetClient& net, WorldSync& world) {
        if (pendingSwap_.active && !policy::SeatSwapPolicy::IsLive(pendingSwap_.startedAt, nowMs)) {
            if (pendingSwap_.exited) {
                iv::Ped me = iv::GetLocalPlayerPed();
                iv::Vehicle vehicle = world.GetLocalVehicleByNetId(pendingSwap_.netId, net.IsHost());
                if (iv::DoesCharExist(me) && !iv::IsCharDead(me) && !iv::IsCharInAnyCar(me) &&
                    iv::DoesVehicleExist(vehicle) && !iv::IsCarDead(vehicle) && NearStoppedCar(me, vehicle)) {
                    const int freeSeat = world.FindSafePassengerSeat(vehicle, pendingSwap_.netId);
                    if (freeSeat >= 0) {
                        iv::LockCarDoors(vehicle, 1);
                        iv::WarpCharIntoCarAsPassenger(me, vehicle, static_cast<uint32_t>(freeSeat));
                    }
                }
            }
            pendingSwap_ = {};
            Notify("Seat swap timed out before confirmation.");
        }
        if (net.IsConnected() && pendingSwap_.active &&
            policy::SeatSwapPolicy::RetryDue(pendingSwap_.lastSentAt, nowMs)) {
            SendSeatSwap(net, pendingSwap_.peerId, pendingSwap_.netId,
                         static_cast<policy::SeatSwapPolicy::Phase>(pendingSwap_.lastPhase), pendingSwap_.lastSeat);
            pendingSwap_.lastSentAt = nowMs;
        }
        if (!net.IsConnected()) return;

#ifdef GCIV_PLAYTEST
        TickWarpTrace(nowMs);
#endif
        TickDeferredPassengerEntry();

        if (net.IsHost()) {
            TickHostWingmanSpawns(nowMs, net, world);
        } else {
            TickRideBack(nowMs, world);
            TickPendingRide(nowMs, world);
            TickPartnerWingmanSeat(nowMs, world);
            TickFullVehicleHelpToast(world);
        }
    }

private:
#ifdef GCIV_PLAYTEST
    // Rig diagnostics: once a second for 12 s after an F7 vehicle warp, log the car and every
    // companion (group member) so a stalled mission can be compared with a real drive.
    uint32_t warpTraceUntilMs_ = 0, warpTraceNextMs_ = 0;
    void TickWarpTrace(uint32_t nowMs) {
        if (warpTraceUntilMs_ == 0) return;
        if (nowMs > warpTraceUntilMs_) { warpTraceUntilMs_ = 0; return; }
        if (nowMs < warpTraceNextMs_) return;
        warpTraceNextMs_ = nowMs + 1000u;
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;
        iv::Vehicle car = 0;
        if (iv::IsCharInAnyCar(me)) iv::StoreCarCharIsInNoSave(me, &car);
        float cx = 0, cy = 0, cz = 0, sp = 0, hd = 0;
        if (iv::DoesVehicleExist(car)) {
            iv::GetCarCoordinates(car, &cx, &cy, &cz);
            iv::GetCarSpeed(car, &sp);
            iv::GetCarHeading(car, &hd);
        } else {
            iv::GetCharCoordinates(me, &cx, &cy, &cz);
        }
        GCIV_LOG("WarpTrace: inCar=%d pos=(%.1f,%.1f,%.1f) speed=%.1f heading=%.0f", car != 0 ? 1 : 0, cx, cy, cz, sp, hd);
        uint32_t group = 0;
        iv::GetPlayerGroup(iv::GetPlayerId(), &group);
        std::vector<iv::Ped> all;
        iv::GetAllPedHandles(all);
        for (iv::Ped p : all) {
            if (p == me || !iv::DoesCharExist(p) || !iv::IsGroupMember(p, group)) continue;
            float x = 0, y = 0, z = 0;
            iv::GetCharCoordinates(p, &x, &y, &z);
            GCIV_LOG("WarpTrace:   companion ped=%d inCar=%d dead=%d pos=(%.1f,%.1f,%.1f)", static_cast<int>(p),
                     car != 0 && iv::IsCharInCar(p, car) ? 1 : 0, iv::IsCharDead(p) ? 1 : 0, x, y, z);
        }
    }
#endif

    struct PendingWingmanSpawn {
        uint32_t requesterId = 0;
        uint32_t modelHash   = 0;
        uint32_t startMs     = 0;
    };

    struct PendingWingmanSeat {
        bool     active          = false;
        uint32_t netId           = 0;
        float    x = 0, y = 0, z = 0;
        uint32_t startMs         = 0;
        uint32_t lastColReqMs    = 0;
        bool     warpedNear      = false;
    };

    // F8 pressed while the Host's new car has no replica here yet: retry until it shows up.
    struct PendingRide {
        bool     active    = false;
        uint32_t netId     = 0;
        uint32_t startMs   = 0;
        uint32_t lastTryMs = 0;
        bool     afterRegroup = false; // nobody asked: no messages while he sits
    };

    struct RideBack {
        bool        want = false;
        iv::Vehicle left = 0; // his copy of the car from before; nobody else needs it
        uint32_t    sinceMs = 0;
    };

    struct PendingSeatSwap {
        bool active = false;
        uint32_t netId = 0;
        uint32_t peerId = 0;
        int8_t originalSeat = -2;
        uint32_t startedAt = 0;
        bool exited = false;
        uint32_t lastSentAt = 0;
        bool initiator = false;
        uint8_t lastPhase = 255;
        int8_t lastSeat = -2;
    };

    static const RemotePlayer* FindRemotePlayer(const WorldSync& world, uint32_t playerId) {
        const auto& players = world.GetRemotePlayers();
        const auto it = players.find(playerId);
        return it == players.end() ? nullptr : &it->second;
    }

    static uint32_t FindSwapPeerId(const WorldSync& world, uint32_t netId, int localSeat) {
        for (const auto& kv : world.GetRemotePlayers()) {
            const auto& rp = kv.second;
            if (rp.hasState && rp.state.vehNetId == netId && (rp.state.flags & PF_IN_VEHICLE) &&
                policy::SeatSwapPolicy::CanStart(localSeat, rp.state.seatIndex, true, false))
                return kv.first;
        }
        return 0;
    }

    static bool NearStoppedCar(iv::Ped me, iv::Vehicle vehicle) {
        float x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0, speed = 0;
        iv::GetCharCoordinates(me, &x, &y, &z);
        iv::GetCarCoordinates(vehicle, &vx, &vy, &vz);
        iv::GetCarSpeed(vehicle, &speed);
        return std::fabs(speed) <= 1.0f && Math::Dist3D(x, y, z, vx, vy, vz) <= 5.0f;
    }

    static int LocalSeat(iv::Vehicle vehicle, iv::Ped ped) {
        if (!ped || !iv::DoesCharExist(ped)) return -2;
        iv::Ped driver = 0;
        iv::GetDriverOfCar(vehicle, &driver);
        if (driver == ped) return policy::SeatSwapPolicy::Driver;
        uint32_t maxPassengers = 0;
        iv::GetMaximumNumberOfPassengers(vehicle, &maxPassengers);
        for (uint32_t seat = 0; seat < std::min<uint32_t>(maxPassengers, 8u); ++seat) {
            iv::Ped occupant = 0;
            iv::GetCharInCarPassengerSeat(vehicle, seat, &occupant);
            if (occupant == ped) return static_cast<int>(seat);
        }
        return -2;
    }

    static void VacateSwapVehicle(iv::Ped ped, iv::Vehicle vehicle) {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        iv::GetCarCoordinates(vehicle, &x, &y, &z);
        iv::WarpCharFromCarToCoord(ped, x + 2.5f, y, policy::PedVerticalSyncPolicy::CenterZToFeetZ(z + 0.3f));
    }

    static void SendSeatSwap(NetClient& net, uint32_t target, uint32_t netId,
                             policy::SeatSwapPolicy::Phase phase, int seat) {
        CoopCmdPayload reply{};
        reply.kind = static_cast<uint8_t>(CoopCmdKind::SwapSeatsReq);
        reply.flag = static_cast<uint8_t>(phase);
        reply.targetPlayerId = target;
        reply.netId = netId;
        reply.seatIndex = static_cast<int8_t>(seat);
        net.SendReliable(MsgType::CoopCmd, reply);
    }

    void HandleSeatSwap(const CoopCmdPayload& cmd, uint32_t senderId, NetClient& net,
                        WorldSync& world, uint32_t nowMs) {
        using Swap = policy::SeatSwapPolicy;
        if (senderId == net.GetLocalPlayerId() || !Swap::IsValidPhase(cmd.flag) || cmd.netId == 0) return;
        const RemotePlayer* peer = FindRemotePlayer(world, senderId);
        if (!peer || !peer->hasState || nowMs - peer->lastStateMs > 3000u) return;
        const auto phase = static_cast<Swap::Phase>(cmd.flag);
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me)) return;
        iv::Vehicle vehicle = 0;
        if (iv::IsCharInAnyCar(me)) iv::StoreCarCharIsInNoSave(me, &vehicle);
        if (phase == Swap::Request || phase == Swap::Offer) {
            if (cmd.targetPlayerId != net.GetLocalPlayerId() || !iv::DoesVehicleExist(vehicle) ||
                iv::IsCarDead(vehicle) || world.GetNetIdForLocalVehicle(vehicle, net.IsHost()) != cmd.netId ||
                peer->state.vehNetId != cmd.netId || peer->state.seatIndex != cmd.seatIndex ||
                !iv::DoesCharExist(peer->ped) || LocalSeat(vehicle, peer->ped) != cmd.seatIndex ||
                LocalSeat(vehicle, me) == cmd.seatIndex) return;
            const int localSeat = LocalSeat(vehicle, me);
            if (!Swap::AcceptStart(phase, localSeat, cmd.seatIndex, pendingSwap_.active) ||
                !(peer->state.flags & PF_IN_VEHICLE) || world.IsCutsceneActive() ||
                !NearStoppedCar(me, vehicle)) return;
            if (phase == Swap::Offer) {
                SwapDriverPassengerSeats(net, world, nowMs);
                return;
            }
            pendingSwap_ = {true, cmd.netId, senderId, static_cast<int8_t>(localSeat), nowMs, false,
                            nowMs, false, static_cast<uint8_t>(Swap::NeedVacate),
                            static_cast<int8_t>(localSeat)};
            const int freeSeat = world.FindSafePassengerSeat(vehicle, cmd.netId);
            // The host passenger's own occupancy is not a story reservation.
            const auto& seats = MissionVehicleSeats::Instance();
            const auto claims = net.IsHost() ? seats.Claims(vehicle, nowMs)
                                             : seats.ReceivedClaims(cmd.netId, nowMs);
            if (!Swap::CanExchange(claims, cmd.seatIndex, freeSeat)) {
                pendingSwap_ = {};
                return;
            }
            if (freeSeat >= 0) {
                iv::LockCarDoors(vehicle, 1);
                iv::WarpCharIntoCarAsPassenger(me, vehicle, static_cast<uint32_t>(freeSeat));
                if (LocalSeat(vehicle, me) == freeSeat) {
                    SendSeatSwap(net, senderId, cmd.netId, Swap::PeerSeated, freeSeat);
                    pendingSwap_.lastPhase = Swap::PeerSeated;
                    pendingSwap_.lastSeat = static_cast<int8_t>(freeSeat);
                    pendingSwap_.lastSentAt = nowMs;
                } else {
                    // A failed move must never trigger a request to eject the passenger.
                    pendingSwap_ = {};
                }
            } else {
                SendSeatSwap(net, senderId, cmd.netId, Swap::NeedVacate, localSeat);
                pendingSwap_.lastSentAt = nowMs;
            }
            return;
        }
        if (!pendingSwap_.active || !Swap::IsLive(pendingSwap_.startedAt, nowMs) ||
            !Swap::AcceptNext(pendingSwap_.lastPhase, phase) || world.IsCutsceneActive() ||
            !Swap::IsTargeted(cmd.targetPlayerId, net.GetLocalPlayerId(),
                senderId, pendingSwap_.peerId, cmd.netId, pendingSwap_.netId)) return;
        if (!iv::DoesVehicleExist(vehicle) && pendingSwap_.exited)
            vehicle = world.GetLocalVehicleByNetId(cmd.netId, net.IsHost());
        if (!iv::DoesVehicleExist(vehicle) || iv::IsCarDead(vehicle) ||
            world.GetNetIdForLocalVehicle(vehicle, net.IsHost()) != cmd.netId) return;
        if (phase <= Swap::PeerSeated && !NearStoppedCar(me, vehicle)) return;
        if (phase == Swap::NeedVacate) {
            if (LocalSeat(vehicle, me) != pendingSwap_.originalSeat ||
                LocalSeat(vehicle, peer->ped) != Swap::Driver || peer->state.vehNetId != cmd.netId ||
                peer->state.seatIndex != Swap::Driver) return;
            VacateSwapVehicle(me, vehicle);
            if (iv::IsCharInCar(me, vehicle)) return;
            pendingSwap_.exited = true;
            pendingSwap_.lastSentAt = nowMs;
            pendingSwap_.lastPhase = Swap::Vacated;
            pendingSwap_.lastSeat = pendingSwap_.originalSeat;
            SendSeatSwap(net, senderId, cmd.netId, Swap::Vacated, pendingSwap_.originalSeat);
        } else if (phase == Swap::Vacated) {
            float speed = 0.0f;
            iv::GetCarSpeed(vehicle, &speed);
            const bool peerVacated = !(peer->state.flags & PF_IN_VEHICLE) &&
                iv::DoesCharExist(peer->ped) && LocalSeat(vehicle, peer->ped) == -2;
            if (!Swap::CanDriverMoveToPassenger(LocalSeat(vehicle, me) == Swap::Driver, peerVacated,
                    iv::DoesVehicleExist(vehicle) && !iv::IsCarDead(vehicle), std::fabs(speed) <= 1.0f) ||
                cmd.seatIndex < 0) return;
            const int freeSeat = world.FindSafePassengerSeat(vehicle, cmd.netId, cmd.seatIndex);
            if (freeSeat != cmd.seatIndex) return;
            iv::WarpCharIntoCarAsPassenger(me, vehicle, static_cast<uint32_t>(freeSeat));
            if (LocalSeat(vehicle, me) != freeSeat) return;
            SendSeatSwap(net, senderId, cmd.netId, Swap::PeerSeated, freeSeat);
            pendingSwap_.lastPhase = Swap::PeerSeated;
            pendingSwap_.lastSeat = static_cast<int8_t>(freeSeat);
            pendingSwap_.lastSentAt = nowMs;
        } else if (phase == Swap::PeerSeated && pendingSwap_.originalSeat >= 0) {
            if (!(peer->state.flags & PF_IN_VEHICLE) || peer->state.vehNetId != cmd.netId ||
                peer->state.seatIndex != cmd.seatIndex || LocalSeat(vehicle, peer->ped) != cmd.seatIndex ||
                (LocalSeat(vehicle, me) != -2 && LocalSeat(vehicle, me) != pendingSwap_.originalSeat)) return;
            if (cmd.seatIndex < 0 || (!pendingSwap_.exited && LocalSeat(vehicle, me) == -2) ||
                iv::DoesCharExist(MissionVehicleSeats::Occupant(vehicle, Swap::Driver)) ||
                policy::MissionSeatPolicy::IsClaimed(world.MissionSeatClaims(vehicle, cmd.netId, nowMs),
                                                     Swap::Driver)) return;
            iv::WarpCharIntoCar(me, vehicle);
            if (LocalSeat(vehicle, me) == Swap::Driver) {
                pendingSwap_.exited = false;
                SendSeatSwap(net, senderId, cmd.netId, Swap::DriverTaken, Swap::Driver);
                pendingSwap_.lastPhase = Swap::DriverTaken;
                pendingSwap_.lastSeat = Swap::Driver;
                pendingSwap_.lastSentAt = nowMs;
            }
        } else if (phase == Swap::DriverTaken && LocalSeat(vehicle, me) >= 0) {
            if (!(peer->state.flags & PF_IN_VEHICLE) || peer->state.vehNetId != cmd.netId ||
                peer->state.seatIndex != Swap::Driver || LocalSeat(vehicle, peer->ped) != Swap::Driver) return;
            SendSeatSwap(net, senderId, cmd.netId, Swap::Confirmed, LocalSeat(vehicle, me));
            pendingSwap_.lastPhase = Swap::Confirmed;
            pendingSwap_.lastSeat = static_cast<int8_t>(LocalSeat(vehicle, me));
            pendingSwap_.lastSentAt = nowMs;
        } else if (phase == Swap::Confirmed) {
            if (!(peer->state.flags & PF_IN_VEHICLE) || peer->state.vehNetId != cmd.netId ||
                LocalSeat(vehicle, peer->ped) != peer->state.seatIndex) return;
            if (pendingSwap_.initiator && LocalSeat(vehicle, me) == Swap::Driver && peer->state.seatIndex >= 0) {
                SendSeatSwap(net, senderId, cmd.netId, Swap::Confirmed, Swap::Driver);
                Notify("Seat swap complete.");
                pendingSwap_ = {};
            } else if (!pendingSwap_.initiator && LocalSeat(vehicle, me) >= 0 &&
                       peer->state.seatIndex == Swap::Driver) {
                Notify("Seat swap complete.");
                pendingSwap_ = {};
            }
        }
    }

    int FindFreePassengerSeat(iv::Vehicle veh) const {
        if (!iv::DoesVehicleExist(veh)) return -1;
        uint32_t maxP = 0;
        iv::GetMaximumNumberOfPassengers(veh, &maxP);
        for (uint32_t s = 0; s < std::min<uint32_t>(maxP, 8); ++s) {
            if (iv::IsCarPassengerSeatFree(veh, s)) {
                return static_cast<int>(s);
            }
        }
        return -1;
    }

    void QueueHostWingmanSpawn(uint32_t requesterId, uint32_t nowMs) {
        // Dedupe pending requests from same player
        for (const auto& req : pendingWingmanSpawns_) {
            if (req.requesterId == requesterId) {
                GCIV_LOG("PartnerRide: Wingman request from player %u ignored (one already pending)",
                         requesterId);
                return;
            }
        }

        uint32_t model = iv::Models::DefaultFallbackCar();
        iv::Ped me = iv::GetLocalPlayerPed();
        if (iv::DoesCharExist(me) && iv::IsCharInAnyCar(me)) {
            iv::Vehicle hostVeh = 0;
            iv::StoreCarCharIsInNoSave(me, &hostVeh);
            if (iv::DoesVehicleExist(hostVeh)) {
                uint32_t hostModel = 0;
                iv::GetCarModel(hostVeh, &hostModel);
                if (hostModel != 0 && iv::IsModelInCdimage(hostModel) && iv::IsThisModelAVehicle(hostModel)) {
                    model = hostModel;
                }
            }
        }

        iv::RequestModel(model);
        pendingWingmanSpawns_.push_back({ requesterId, model, nowMs });
        GCIV_LOG("PartnerRide: Queued Wingman car (model=0x%08X) for player %u", model, requesterId);
    }

    void TickHostWingmanSpawns(uint32_t nowMs, NetClient& net, WorldSync& world) {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;

        for (auto it = pendingWingmanSpawns_.begin(); it != pendingWingmanSpawns_.end();) {
            if (nowMs - it->startMs > 5000) {
                GCIV_LOG("PartnerRide: Wingman spawn for player %u timed out (model 0x%08X not loaded in 5s)",
                         it->requesterId, it->modelHash);
                iv::MarkModelAsNoLongerNeeded(it->modelHash);
                it = pendingWingmanSpawns_.erase(it);
                continue;
            }
            if (!iv::HasModelLoaded(it->modelHash)) {
                ++it;
                continue;
            }

            // Pick a safe spawn spot with > 4.5m clearance from Host
            float hx = 0, hy = 0, hz = 0, hh = 0;
            iv::GetCharCoordinates(me, &hx, &hy, &hz);
            iv::GetCharHeading(me, &hh);

            float sx = hx, sy = hy, sz = hz, sh = hh;
            float rx = 0, ry = 0, rz = 0, rh = 0;
            bool foundClear = false;

            if (iv::GetClosestCarNodeWithHeading(hx + 6.0f, hy + 6.0f, hz, &rx, &ry, &rz, &rh)) {
                if (Math::Dist3D(hx, hy, hz, rx, ry, rz) >= 4.5f && Math::Dist3D(hx, hy, hz, rx, ry, rz) <= 35.0f) {
                    sx = rx; sy = ry; sz = rz + 0.35f; sh = rh;
                    foundClear = true;
                }
            }
            if (!foundClear) {
                float ox = 0, oy = 0, oz = 0;
                iv::GetOffsetFromCharInWorldCoords(me, 5.2f, -4.5f, 0.4f, &ox, &oy, &oz);
                float gz = oz;
                if (iv::GetGroundZFor3dCoord(ox, oy, oz + 3.0f, &gz)) oz = gz + 0.35f;
                sx = ox; sy = oy; sz = oz; sh = hh;
            }

            iv::Vehicle v = 0;
            iv::CreateCar(it->modelHash, sx, sy, sz, &v, true);
            iv::MarkModelAsNoLongerNeeded(it->modelHash);

            if (iv::DoesVehicleExist(v)) {
                iv::SetCarHeading(v, sh);
                iv::SetCarOnGroundProperly(v);
                iv::SetCarAsMissionCar(v);
                iv::LockCarDoors(v, 1);
                iv::SetCarEngineOn(v, true, true);
                iv::SetCarForwardSpeed(v, 0.0f);

                uint32_t netId = world.RegisterHostWingmanVehicle(v, it->requesterId);
                CoopCmdPayload reply{};
                reply.kind           = static_cast<uint8_t>(CoopCmdKind::WingmanReady);
                reply.targetPlayerId = it->requesterId;
                reply.netId          = netId;
                reply.x              = sx;
                reply.y              = sy;
                reply.z              = sz;
                net.SendReliable(MsgType::CoopCmd, reply);

                Notify("Spawned Wingman ride for Co-op Partner.");
                GCIV_LOG("PartnerRide: Spawned Wingman car netId=%u for player %u at (%.1f, %.1f, %.1f)",
                         netId, it->requesterId, sx, sy, sz);
            }

            it = pendingWingmanSpawns_.erase(it);
        }
    }

    static policy::RideAlongPolicy::Seating SeatingOf(iv::Ped me, iv::Vehicle veh) {
        policy::RideAlongPolicy::Seating s;
        s.inCar     = iv::IsCharInCar(me, veh);
        s.sitting   = iv::IsCharSittingInCar(me, veh);
        s.holdsSeat = LocalSeat(veh, me) != -2;
        float x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0;
        iv::GetCharCoordinates(me, &x, &y, &z);
        iv::GetCarCoordinates(veh, &vx, &vy, &vz);
        s.distToCarM = Math::Dist3D(x, y, z, vx, vy, vz);
        return s;
    }

    // Moves a ped that only half-belongs to a car (stale in-car state, mid-entry task, seat
    // listed but ped drawn outside) out first, then warps it into a free passenger seat.
    bool SeatInHostCar(iv::Ped me, iv::Vehicle hostVeh, uint32_t hostNetId, WorldSync& world) {
        float hx = 0, hy = 0, hz = 0;
        iv::GetCarCoordinates(hostVeh, &hx, &hy, &hz);
        iv::LockCarDoors(hostVeh, 1);
        deferredPassEntry_ = {};
        if (policy::RideAlongPolicy::NeedsEjectBeforeSeating(SeatingOf(me, hostVeh), iv::IsCharInAnyCar(me))) {
            iv::ClearCharTasksImmediately(me);
            iv::WarpCharFromCarToCoord(me, hx + 2.0f, hy,
                policy::PedVerticalSyncPolicy::CenterZToFeetZ(hz + 0.3f));
        }
        const int freeSeat = world.FindSafePassengerSeat(hostVeh, hostNetId);
        if (freeSeat < 0) return false;
        iv::WarpCharIntoCarAsPassenger(me, hostVeh, static_cast<uint32_t>(freeSeat));
        return policy::RideAlongPolicy::IsTrulySeated(SeatingOf(me, hostVeh));
    }

    void TickRideBack(uint32_t nowMs, WorldSync& world) {
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;
        if (rideBack_.left != 0 && !rideBack_.want && !pendingRide_.active) {
            // Seated in the new copy, or it came to nothing. The old one stays if he still sits in it.
            if (iv::DoesVehicleExist(rideBack_.left) && !iv::IsCharInCar(me, rideBack_.left)) iv::DeleteCar(&rideBack_.left);
            rideBack_.left = 0;
        }
        if (!rideBack_.want) return;
        if (rideBack_.sinceMs == 0) rideBack_.sinceMs = nowMs ? nowMs : 1u;
        const RemotePlayer* host = world.GetHostRemotePlayer();
        const bool known = host && host->hasState;
        float x = 0, y = 0, z = 0;
        iv::GetCharCoordinates(me, &x, &y, &z);
        using Ride = policy::RideAlongPolicy;
        const auto next = Ride::OnBack(known, known && (host->state.flags & PF_IN_VEHICLE) && host->state.vehNetId != 0,
                                       known ? Math::Dist3D(x, y, z, host->state.posX, host->state.posY, host->state.posZ) : 0.0f,
                                       nowMs - rideBack_.sinceMs);
        if (next == Ride::Back::Wait) return;
        rideBack_.want = false;
        GCIV_LOG("RideBack: %s", next == Ride::Back::Drop ? "the Host is not driving any more" : "into the Host's car again");
        if (next == Ride::Back::Seat) pendingRide_ = {true, host->state.vehNetId, nowMs, 0u, true};
        if (next == Ride::Back::Regroup)
            world.BeginFadeRegroup(host->state.posX, host->state.posY, host->state.posZ, host->state.vehNetId, 0, nowMs);
    }

    void TickPendingRide(uint32_t nowMs, WorldSync& world) {
        const uint32_t ride = world.TakeRideToCheck();
        if (ride != 0 && !pendingRide_.active) pendingRide_ = {true, ride, nowMs, 0u, true};
        if (!pendingRide_.active) return;
        using Ride = policy::RideAlongPolicy;
        const RemotePlayer* host = world.GetHostRemotePlayer();
        iv::Ped me = iv::GetLocalPlayerPed();
        const bool same = host && host->hasState && (host->state.flags & PF_IN_VEHICLE) != 0 &&
                          host->state.vehNetId == pendingRide_.netId && iv::DoesCharExist(me);
        const iv::Vehicle veh = same ? world.GetLocalVehicleByNetId(pendingRide_.netId, false) : 0;
        const bool replica = veh != 0 && iv::DoesVehicleExist(veh);
        const bool seated = pendingRide_.afterRegroup && replica && Ride::IsTrulySeated(SeatingOf(me, veh));
        if (seated && iv::IsControlPressed(0u, iv::INPUT_ENTER)) { // he wants out: not our business any more
            pendingRide_ = {};
            return;
        }
        switch (pendingRide_.afterRegroup
                    ? Ride::OnTickAfterRegroup(same, replica, seated, pendingRide_.lastTryMs != 0, pendingRide_.startMs, nowMs)
                    : Ride::OnTick(same, replica, pendingRide_.startMs, nowMs)) {
            case Ride::Wait::Keep:
                return;
            case Ride::Wait::Cancel:
                pendingRide_ = {};
                return;
            case Ride::Wait::GiveUp:
                pendingRide_ = {};
                Notify("Mission Host's car did not sync. Press F8 to try again.");
                return;
            case Ride::Wait::TrySeat:
                if (!Ride::RetryDue(pendingRide_.lastTryMs, nowMs)) return;
                pendingRide_.lastTryMs = (nowMs != 0u) ? nowMs : 1u;
                if (SeatInHostCar(me, veh, pendingRide_.netId, world)) {
                    if (pendingRide_.afterRegroup) {
                        GCIV_LOG("FadeRegroup: seated again in net=%u, %u ms after the fade", pendingRide_.netId, nowMs - pendingRide_.startMs);
                        return;
                    }
                    pendingRide_ = {};
                    Notify("Seated with Mission Host!");
                }
                return;
        }
    }

    void TickPartnerWingmanSeat(uint32_t nowMs, WorldSync& world) {
        if (!pendingSeat_.active) {
            if (policy::WingmanRequestPolicy::RequestUnanswered(wingmanReqMs_, nowMs)) {
                wingmanReqMs_ = 0;
                Notify("Host did not spawn a Wingman ride. Press F8 to try again.");
            }
            return;
        }
        if (nowMs - pendingSeat_.startMs > 5500) {
            pendingSeat_.active = false;
            Notify("Wingman ride timed out. Press F8 to try again.");
            return;
        }

        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;

        iv::Vehicle v = world.GetLocalVehicleByNetId(pendingSeat_.netId, false);
        if (!iv::DoesVehicleExist(v)) {
            float lx = 0, ly = 0, lz = 0;
            iv::GetCharCoordinates(me, &lx, &ly, &lz);
            float d = Math::Dist3D(lx, ly, lz, pendingSeat_.x, pendingSeat_.y, pendingSeat_.z);
            if (d > 80.0f && !pendingSeat_.warpedNear) {
                pendingSeat_.warpedNear = true;
                iv::RequestCollisionAtPosn(pendingSeat_.x, pendingSeat_.y, pendingSeat_.z);
                const float feetZ = policy::PedVerticalSyncPolicy::CenterZToFeetZ(pendingSeat_.z + 0.3f);
                if (iv::IsCharInAnyCar(me)) {
                    iv::WarpCharFromCarToCoord(me, pendingSeat_.x + 2.5f, pendingSeat_.y, feetZ);
                } else {
                    iv::SetCharCoordinates(me, pendingSeat_.x + 2.5f, pendingSeat_.y, feetZ);
                }
                pendingSeat_.lastColReqMs = nowMs;
            } else if (pendingSeat_.lastColReqMs == 0 || (nowMs - pendingSeat_.lastColReqMs >= 1000)) {
                // Throttle RequestCollisionAtPosn to 1 Hz (calling it every frame tanks FPS to ~14!)
                pendingSeat_.lastColReqMs = nowMs;
                iv::RequestCollisionAtPosn(pendingSeat_.x, pendingSeat_.y, pendingSeat_.z);
            }
            return;
        }

        iv::LockCarDoors(v, 1);
        if (iv::IsCharInAnyCar(me)) {
            iv::Vehicle cur = 0;
            iv::StoreCarCharIsInNoSave(me, &cur);
            if (cur != v) {
                iv::WarpCharFromCarToCoord(me, pendingSeat_.x + 2.0f, pendingSeat_.y,
                    policy::PedVerticalSyncPolicy::CenterZToFeetZ(pendingSeat_.z + 0.3f));
            }
        }
        iv::WarpCharIntoCar(me, v);
        if (iv::IsCharInCar(me, v)) {
            pendingSeat_.active = false;
            Notify("Seated in your synced Wingman ride!");
        }
    }

    void TickFullVehicleHelpToast(WorldSync& world) {
        const RemotePlayer* host = world.GetHostRemotePlayer();
        if (!host || !host->hasState) return;
        if ((host->state.flags & PF_IN_VEHICLE) == 0 || host->state.vehNetId == 0) return;

        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;

        float lx = 0, ly = 0, lz = 0;
        iv::GetCharCoordinates(me, &lx, &ly, &lz);
        if (Math::Dist3D(lx, ly, lz, host->state.posX, host->state.posY, host->state.posZ) > 18.0f) return;

        iv::Vehicle hostVeh = world.GetLocalVehicleByNetId(host->state.vehNetId, false);
        if (!iv::DoesVehicleExist(hostVeh)) return;
        if (iv::IsCharInCar(me, hostVeh)) return;

        // Once per Host vehicle: standing next to a full car is not a reason to nag.
        if (!policy::WingmanRequestPolicy::ShouldShowFullHint(lastFullHintNetId_, host->state.vehNetId)) return;
        if (FindFreePassengerSeat(hostVeh) < 0) {
            lastFullHintNetId_ = host->state.vehNetId;
            Notify("Host's vehicle is full - press F8 for a synced Wingman ride");
        }
    }

    struct DeferredPassengerEntry {
        iv::Vehicle veh            = 0;
        uint32_t    seat           = 0;
        uint8_t     reassertFrames = 0;
    };

    void TickDeferredPassengerEntry() {
        if (deferredPassEntry_.reassertFrames == 0) return;
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me) ||
            !iv::DoesVehicleExist(deferredPassEntry_.veh) ||
            iv::IsCharInCar(me, deferredPassEntry_.veh)) {
            deferredPassEntry_ = {};
            return;
        }
        // Re-assert after frame 0 so GTA IV's native INPUT_ENTER handler (which runs later
        // on the same tick and tries to jack driver or enter another nearby car) cannot clobber us.
        iv::Vehicle usingVeh = 0;
        iv::GetCarCharIsUsing(me, &usingVeh);
        if (deferredPassEntry_.reassertFrames == 3u || usingVeh != deferredPassEntry_.veh) {
            iv::LockCarDoors(deferredPassEntry_.veh, 1);
            iv::ClearCharTasks(me);
            iv::TaskEnterCarAsPassenger(me, deferredPassEntry_.veh, 10000u, deferredPassEntry_.seat);
        }
        --deferredPassEntry_.reassertFrames;
        if (deferredPassEntry_.reassertFrames == 0) {
            deferredPassEntry_.veh = 0;
        }
    }

    void StartPassengerEntry(iv::Ped me, iv::Vehicle veh, int seat, uint32_t nowMs, bool fromEnterKey) {
        iv::LockCarDoors(veh, 1);
        float speed = 0.0f;
        iv::GetCarSpeed(veh, &speed);
        bool snap = policy::PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(
            lastPassEnterVeh_ == veh, lastPassEnterMs_, nowMs, speed);
        lastPassEnterVeh_ = veh;
        lastPassEnterMs_  = (nowMs != 0u) ? nowMs : 1u;

        if (snap) {
            deferredPassEntry_ = {};
            iv::WarpCharIntoCarAsPassenger(me, veh, static_cast<uint32_t>(seat));
            Notify("Seated in passenger seat.");
        } else {
            iv::ClearCharTasks(me);
            iv::TaskEnterCarAsPassenger(me, veh, 10000u, static_cast<uint32_t>(seat));
            if (fromEnterKey) {
                deferredPassEntry_.veh            = veh;
                deferredPassEntry_.seat           = static_cast<uint32_t>(seat);
                deferredPassEntry_.reassertFrames = 3u;
            }
            Notify(fromEnterKey
                       ? "Entering teammate's car... (press F/G again to snap in)"
                       : "Entering passenger seat... (tap G again to snap in)");
        }
    }

    void Notify(const std::string& msg) {
        if (toastFn_) toastFn_(msg);
    }

    ToastFn toastFn_;
    std::vector<PendingWingmanSpawn> pendingWingmanSpawns_;
    PendingWingmanSeat               pendingSeat_{};
    PendingRide                      pendingRide_{};
    RideBack                         rideBack_{};
    PendingSeatSwap                  pendingSwap_{};
    DeferredPassengerEntry           deferredPassEntry_{};
    uint32_t                         lastFullVehHintMs_ = 0;
    uint32_t                         lastFullHintNetId_ = 0;
    uint32_t                         wingmanReqMs_      = 0;
    iv::Vehicle                      lastPassEnterVeh_  = 0;
    uint32_t                         lastPassEnterMs_   = 0;
};

} // namespace gciv
