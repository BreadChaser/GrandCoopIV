#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "world_sync.hpp"
#include "../shared/protocol.hpp"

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
        pendingWingmanSpawns_.clear();
        pendingSeat_.active = false;
        lastFullVehHintMs_  = 0;
    }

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
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me)) return;

        // 1. If Host is in a synced vehicle with an open passenger seat -> seat directly!
        if ((host->state.flags & PF_IN_VEHICLE) != 0 && host->state.vehNetId != 0) {
            iv::Vehicle hostVeh = world.GetLocalVehicleByNetId(host->state.vehNetId, false);
            if (iv::DoesVehicleExist(hostVeh)) {
                if (iv::IsCharInCar(me, hostVeh)) {
                    Notify("Already riding with Mission Host!");
                    return;
                }
                int freeSeat = FindFreePassengerSeat(hostVeh);
                if (freeSeat >= 0) {
                    iv::LockCarDoors(hostVeh, 1);
                    if (iv::IsCharInAnyCar(me)) {
                        float hx = 0, hy = 0, hz = 0;
                        iv::GetCarCoordinates(hostVeh, &hx, &hy, &hz);
                        iv::WarpCharFromCarToCoord(me, hx + 2.0f, hy, hz + 0.5f);
                    }
                    iv::WarpCharIntoCarAsPassenger(me, hostVeh, static_cast<uint32_t>(freeSeat));
                    if (iv::IsCharInCar(me, hostVeh)) {
                        Notify("Seated with Mission Host!");
                        return;
                    }
                }
            }
        }

        // 2. Host's vehicle is full (or Host is on foot) -> request synced Wingman car from Host
        CoopCmdPayload cmd{};
        cmd.kind           = static_cast<uint8_t>(CoopCmdKind::SpawnWingmanReq);
        cmd.targetPlayerId = net.GetHostPlayerId();
        net.SendReliable(MsgType::CoopCmd, cmd);
        Notify("Requesting synced Wingman ride from Host...");
        (void)nowMs;
    }

    // F11 Teleport to Host
    void TeleportToHost(NetClient& net, WorldSync& world, uint32_t nowMs) {
        if (!net.IsConnected()) {
            Notify("Not connected to a server.");
            return;
        }
        if (net.IsHost()) {
            Notify("You are already the Mission Host.");
            return;
        }
        const RemotePlayer* host = world.GetHostRemotePlayer();
        if (!host || !host->hasState) {
            Notify("Mission Host position unavailable.");
            return;
        }

        int8_t freeSeat = -2;
        uint32_t vehNet = 0;
        if ((host->state.flags & PF_IN_VEHICLE) != 0 && host->state.vehNetId != 0) {
            vehNet = host->state.vehNetId;
            iv::Vehicle v = world.GetLocalVehicleByNetId(vehNet, false);
            if (iv::DoesVehicleExist(v)) {
                int s = FindFreePassengerSeat(v);
                if (s >= 0) freeSeat = static_cast<int8_t>(s);
            }
        }
        world.BeginFadeRegroup(host->state.posX, host->state.posY, host->state.posZ, vehNet, freeSeat, nowMs);
        Notify("Regrouping with Mission Host...");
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
                int s = FindFreePassengerSeat(v);
                if (s >= 0) cmd.seatIndex = static_cast<int8_t>(s);
            }
        }
        net.SendReliable(MsgType::CoopCmd, cmd);
        Notify("Summoned all co-op players to your location.");
    }

    // Swap driver <-> passenger seat cleanly
    void SwapDriverPassengerSeats(NetClient& net, WorldSync& world) {
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || !iv::IsCharInAnyCar(me)) {
            Notify("Get inside a vehicle to swap seats.");
            return;
        }
        iv::Vehicle v = 0;
        iv::StoreCarCharIsInNoSave(me, &v);
        if (!iv::DoesVehicleExist(v)) return;

        iv::Ped drv = 0;
        iv::GetDriverOfCar(v, &drv);
        iv::LockCarDoors(v, 1);

        if (drv == me) {
            int freeSeat = FindFreePassengerSeat(v);
            if (freeSeat >= 0) {
                iv::WarpCharIntoCarAsPassenger(me, v, static_cast<uint32_t>(freeSeat));
                Notify("Moved to passenger seat.");
            } else {
                // Ask peer to swap
                CoopCmdPayload cmd{};
                cmd.kind  = static_cast<uint8_t>(CoopCmdKind::SwapSeatsReq);
                cmd.netId = world.GetNetIdForLocalVehicle(v, net.IsHost());
                if (net.IsConnected()) net.SendReliable(MsgType::CoopCmd, cmd);
                Notify("Requested seat swap.");
            }
        } else {
            if (!iv::DoesCharExist(drv)) {
                iv::WarpCharIntoCar(me, v);
                Notify("Moved to driver seat.");
            } else {
                CoopCmdPayload cmd{};
                cmd.kind  = static_cast<uint8_t>(CoopCmdKind::SwapSeatsReq);
                cmd.netId = world.GetNetIdForLocalVehicle(v, net.IsHost());
                if (net.IsConnected()) net.SendReliable(MsgType::CoopCmd, cmd);
                Notify("Requested seat swap with driver.");
            }
        }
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
                pendingSeat_.active  = true;
                pendingSeat_.netId   = cmd.netId;
                pendingSeat_.x       = cmd.x;
                pendingSeat_.y       = cmd.y;
                pendingSeat_.z       = cmd.z;
                pendingSeat_.startMs = nowMs;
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
                Notify("Regrouping with new Mission Host...");
                break;
            }
            case CoopCmdKind::SwapSeatsReq: {
                if (senderId == net.GetLocalPlayerId() || cmd.netId == 0) return;
                iv::Ped me = iv::GetLocalPlayerPed();
                if (!iv::DoesCharExist(me) || !iv::IsCharInAnyCar(me)) return;
                iv::Vehicle myVeh = 0;
                iv::StoreCarCharIsInNoSave(me, &myVeh);
                if (world.GetNetIdForLocalVehicle(myVeh, net.IsHost()) != cmd.netId) return;

                iv::Ped drv = 0;
                iv::GetDriverOfCar(myVeh, &drv);
                if (drv == me) {
                    int freeSeat = FindFreePassengerSeat(myVeh);
                    if (freeSeat >= 0) {
                        iv::WarpCharIntoCarAsPassenger(me, myVeh, static_cast<uint32_t>(freeSeat));
                    }
                } else {
                    iv::WarpCharIntoCar(me, myVeh);
                }
                break;
            }
            case CoopCmdKind::NotifyToast: {
                char msg[65] = {};
                std::memcpy(msg, cmd.text, 64);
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
        if (!net.IsConnected()) return;

        if (net.IsHost()) {
            TickHostWingmanSpawns(nowMs, net, world);
        } else {
            TickPartnerWingmanSeat(nowMs, world);
            TickFullVehicleHelpToast(nowMs, world);
        }
    }

private:
    struct PendingWingmanSpawn {
        uint32_t requesterId = 0;
        uint32_t modelHash   = 0;
        uint32_t startMs     = 0;
    };

    struct PendingWingmanSeat {
        bool     active  = false;
        uint32_t netId   = 0;
        float    x = 0, y = 0, z = 0;
        uint32_t startMs = 0;
    };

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
            if (req.requesterId == requesterId) return;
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
                it = pendingWingmanSpawns_.erase(it);
                continue;
            }
            if (!iv::HasModelLoaded(it->modelHash)) {
                iv::RequestModel(it->modelHash);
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

    void TickPartnerWingmanSeat(uint32_t nowMs, WorldSync& world) {
        if (!pendingSeat_.active) return;
        if (nowMs - pendingSeat_.startMs > 5500) {
            pendingSeat_.active = false;
            Notify("Wingman ride timed out. Press F8 to try again.");
            return;
        }

        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me)) return;

        iv::Vehicle v = world.GetLocalVehicleByNetId(pendingSeat_.netId, false);
        if (!iv::DoesVehicleExist(v)) {
            // Request collision near Wingman spawn while vehicle streams in
            iv::RequestCollisionAtPosn(pendingSeat_.x, pendingSeat_.y, pendingSeat_.z);
            return;
        }

        iv::LockCarDoors(v, 1);
        if (iv::IsCharInAnyCar(me)) {
            iv::Vehicle cur = 0;
            iv::StoreCarCharIsInNoSave(me, &cur);
            if (cur != v) {
                iv::WarpCharFromCarToCoord(me, pendingSeat_.x + 2.0f, pendingSeat_.y, pendingSeat_.z + 0.5f);
            }
        }
        iv::WarpCharIntoCar(me, v);
        if (iv::IsCharInCar(me, v)) {
            pendingSeat_.active = false;
            Notify("Seated in your synced Wingman ride!");
        }
    }

    void TickFullVehicleHelpToast(uint32_t nowMs, WorldSync& world) {
        if (nowMs - lastFullVehHintMs_ < 20000) return;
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

        if (FindFreePassengerSeat(hostVeh) < 0) {
            lastFullVehHintMs_ = nowMs;
            Notify("Host's vehicle is full - press F8 for a synced Wingman ride");
        }
    }

    void Notify(const std::string& msg) {
        if (toastFn_) toastFn_(msg);
    }

    ToastFn toastFn_;
    std::vector<PendingWingmanSpawn> pendingWingmanSpawns_;
    PendingWingmanSeat               pendingSeat_{};
    uint32_t                         lastFullVehHintMs_ = 0;
};

} // namespace gciv
