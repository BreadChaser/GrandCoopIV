#pragma once

// World-sync telemetry snapshot builders, extracted from world_sync.hpp so the
// god header stays reviewable. These are templates: the actual container types
// (RemotePlayer map, synced vehicle/ped maps) live in world_sync.hpp, so the
// caller passes references and there is no circular include.
//
// SendSyncTelemetry is always compiled (3s cadence); SendDeepTelemetry is only
// instantiated when the caller guards it with GCIV_DEV_TELEMETRY, so both
// release and dev builds stay warning-clean.

#include "deep_telemetry.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "world_env_helpers.hpp"
#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <unordered_set>
#include <vector>

namespace gciv {
namespace worldtelem {

struct Hooks {
    std::function<uint32_t(iv::Vehicle, bool)> getNetIdForLocalVehicle;
    std::function<size_t(bool)>                syncedVehicleCount;
    std::function<size_t(bool)>                syncedPedCount;
    std::function<bool()>                      cutsceneActive;
};

namespace detail {
inline float Dist3D(float ax, float ay, float az, float bx, float by, float bz) {
    float dx = ax - bx, dy = ay - by, dz = az - bz;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
} // namespace detail

template <typename RemoteMap>
void SendSyncTelemetry(const RemoteMap& remotes, bool isHost, iv::Ped localPed,
                       NetClient& net, const Hooks& hooks,
                       std::vector<iv::Ped>& tmpPeds, std::vector<iv::Vehicle>& tmpVehs) {
    if (!net.IsConnected() || !iv::DoesCharExist(localPed)) return;

    CoopCmdPayload cmd{};
    cmd.kind = static_cast<uint8_t>(CoopCmdKind::SyncTelemetry);
    iv::GetCharCoordinates(localPed, &cmd.x, &cmd.y, &cmd.z);
    cmd.seatIndex = -2;
    if (iv::IsCharInAnyCar(localPed)) {
        iv::Vehicle v = 0;
        iv::StoreCarCharIsInNoSave(localPed, &v);
        if (iv::DoesVehicleExist(v)) {
            if (hooks.getNetIdForLocalVehicle) cmd.netId = hooks.getNetIdForLocalVehicle(v, isHost);
            iv::Ped drv = 0;
            iv::GetDriverOfCar(v, &drv);
            if (drv == localPed) {
                cmd.seatIndex = -1;
            } else {
                cmd.seatIndex = 0;
                uint32_t maxP = 0;
                iv::GetMaximumNumberOfPassengers(v, &maxP);
                for (uint32_t s = 0; s < std::min<uint32_t>(maxP, 8); ++s) {
                    iv::Ped occ = 0;
                    iv::GetCharInCarPassengerSeat(v, s, &occ);
                    if (occ == localPed) { cmd.seatIndex = static_cast<int8_t>(s); break; }
                }
            }
        }
    }

    uint32_t visRemotes = 0;
    for (const auto& kv : remotes) {
        if (iv::DoesCharExist(kv.second.ped)) ++visRemotes;
    }
    cmd.flag           = static_cast<uint8_t>(std::min<uint32_t>(visRemotes, 255u));
    cmd.targetPlayerId = static_cast<uint32_t>(remotes.size());

    uint32_t hp = 0, wanted = 0, hr = 0, mn = 0, weather = 0;
    iv::GetCharHealth(localPed, &hp);
    iv::StoreWantedLevel(iv::GetPlayerId(), &wanted);
    iv::GetTimeOfDay(&hr, &mn);
    iv::GetCurrentWeather(&weather);
    iv::GetAllPedHandles(tmpPeds);
    iv::GetAllVehicleHandles(tmpVehs);

    const size_t syncedVeh = hooks.syncedVehicleCount ? hooks.syncedVehicleCount(isHost) : 0;
    const size_t syncedPed = hooks.syncedPedCount ? hooks.syncedPedCount(isHost) : 0;
    const bool cutActive   = hooks.cutsceneActive ? hooks.cutsceneActive() : false;

    std::snprintf(cmd.text, sizeof(cmd.text),
                  "ep=%d hp=%u w=%u t=%02u:%02u we=%u m=%d c=%d p=%u v=%u sv=%u sp=%u",
                  IVHooks::Instance().GetCurrentEpisodeMemory(),
                  static_cast<unsigned>(std::min<uint32_t>(hp, 999u)),
                  static_cast<unsigned>(std::min<uint32_t>(wanted, 6u)),
                  static_cast<unsigned>(hr % 24u),
                  static_cast<unsigned>(mn % 60u),
                  static_cast<unsigned>(weather & 0xFFu),
                  iv::GetMissionFlag() ? 1 : 0,
                  cutActive ? 1 : 0,
                  static_cast<unsigned>(tmpPeds.size()),
                  static_cast<unsigned>(tmpVehs.size()),
                  static_cast<unsigned>(syncedVeh),
                  static_cast<unsigned>(syncedPed));
    net.SendUnreliable(MsgType::CoopCmd, cmd);
}

template <typename RemoteMap, typename HostVehMap, typename PartnerVehMap,
          typename HostPedMap, typename PartnerPedMap, typename BlipVec>
void SendDeepTelemetry(const RemoteMap& remotes,
                       const HostVehMap& hostVehs, const PartnerVehMap& partnerVehs,
                       const HostPedMap& hostPeds, const PartnerPedMap& partnerPeds,
                       const BlipVec& syncedBlips,
                       telem::DeepCounters& counters,
                       uint32_t nowMs, iv::Ped localPed, NetClient& net,
                       const Hooks& hooks,
                       std::vector<iv::Ped>& tmpPeds, std::vector<iv::Vehicle>& tmpVehs) {
    if (!net.IsConnected() || !iv::DoesCharExist(localPed)) return;
    const bool isHost = net.IsHost();
    float lx = 0, ly = 0, lz = 0;
    iv::GetCharCoordinates(localPed, &lx, &ly, &lz);

    uint32_t localVehNet = 0;
    int8_t localSeat = -2;
    if (iv::IsCharInAnyCar(localPed)) {
        iv::Vehicle v = 0;
        iv::StoreCarCharIsInNoSave(localPed, &v);
        if (iv::DoesVehicleExist(v)) {
            if (hooks.getNetIdForLocalVehicle) localVehNet = hooks.getNetIdForLocalVehicle(v, isHost);
            iv::Ped drv = 0;
            iv::GetDriverOfCar(v, &drv);
            localSeat = (drv == localPed) ? -1 : 0;
        }
    }

    uint32_t streamPending = 0;
    std::vector<telem::RemSnap> rems;
    rems.reserve(remotes.size());
    for (const auto& kv : remotes) {
        const auto& rp = kv.second;
        if (rp.streamingModel != 0 || rp.upgradeStreamModel != 0) ++streamPending;
        telem::RemSnap rs{};
        rs.playerId = rp.playerId;
        rs.ageMs = rp.hasState ? (nowMs - rp.lastStateMs) : 99999u;
        rs.stateX = rp.state.posX;
        rs.stateY = rp.state.posY;
        rs.stateZ = rp.state.posZ;
        rs.distState = rp.hasState ? detail::Dist3D(lx, ly, lz, rp.state.posX, rp.state.posY, rp.state.posZ) : 9999.0f;
        rs.pedExists = iv::DoesCharExist(rp.ped) ? 1 : 0;
        if (rs.pedExists) {
            float px = 0, py = 0, pz = 0;
            iv::GetCharCoordinates(rp.ped, &px, &py, &pz);
            rs.pedErr = detail::Dist3D(px, py, pz, rp.state.posX, rp.state.posY, rp.state.posZ);
            rs.pedInCar = iv::IsCharInAnyCar(rp.ped) ? 1 : 0;
        }
        rs.stateInCar = (rp.state.flags & PF_IN_VEHICLE) ? 1 : 0;
        rs.stateVehNet = rp.state.vehNetId;
        rs.streamingModel = (rp.streamingModel != 0) ? rp.streamingModel : rp.upgradeStreamModel;
        rs.flags = rp.state.flags;
        rems.push_back(rs);
    }

    std::vector<telem::VehSnap> vehs;
    if (isHost) {
        vehs.reserve(hostVehs.size());
        for (const auto& kv : hostVehs) {
            if (!iv::DoesVehicleExist(kv.second)) continue;
            telem::VehSnap vs{};
            vs.netId = kv.first;
            vs.exists = 1;
            iv::GetCarModel(kv.second, &vs.model);
            iv::GetCarCoordinates(kv.second, &vs.x, &vs.y, &vs.z);
            vs.dist = detail::Dist3D(lx, ly, lz, vs.x, vs.y, vs.z);
            iv::GetCarHealth(kv.second, &vs.hp);
            vs.dead = iv::IsCarDead(kv.second) ? 1 : 0;
            iv::Ped drv = 0;
            iv::GetDriverOfCar(kv.second, &drv);
            vs.hasDrv = iv::DoesCharExist(drv) ? 1 : 0;
            telem::FillVehDoorBits(kv.second, vs);
            vehs.push_back(vs);
        }
    } else {
        vehs.reserve(partnerVehs.size());
        for (const auto& kv : partnerVehs) {
            const auto& e = kv.second;
            if (e.streamingModel != 0) ++streamPending;
            telem::VehSnap vs{};
            vs.netId = e.netId;
            vs.model = e.data.modelHash;
            vs.exists = iv::DoesVehicleExist(e.handle) ? 1 : 0;
            if (vs.exists) {
                iv::GetCarCoordinates(e.handle, &vs.x, &vs.y, &vs.z);
                iv::GetCarHealth(e.handle, &vs.hp);
                vs.dead = iv::IsCarDead(e.handle) ? 1 : 0;
                iv::Ped drv = 0;
                iv::GetDriverOfCar(e.handle, &drv);
                vs.hasDrv = iv::DoesCharExist(drv) ? 1 : 0;
                telem::FillVehDoorBits(e.handle, vs);
            } else {
                vs.x = e.data.posX; vs.y = e.data.posY; vs.z = e.data.posZ;
            }
            vs.dist = detail::Dist3D(lx, ly, lz, vs.x, vs.y, vs.z);
            vehs.push_back(vs);
        }
    }

    std::vector<telem::PedSnap> peds;
    if (isHost) {
        peds.reserve(hostPeds.size());
        for (const auto& kv : hostPeds) {
            if (!iv::DoesCharExist(kv.second)) continue;
            telem::PedSnap ps{};
            ps.netId = kv.first;
            ps.exists = 1;
            iv::GetCharCoordinates(kv.second, &ps.x, &ps.y, &ps.z);
            ps.dist = detail::Dist3D(lx, ly, lz, ps.x, ps.y, ps.z);
            iv::GetCharHealth(kv.second, &ps.hp);
            ps.dead = iv::IsCharDead(kv.second) ? 1 : 0;
            ps.combat = iv::IsPedInCombat(kv.second) ? 1 : 0;
            ps.shooting = iv::IsCharShooting(kv.second) ? 1 : 0;
            iv::GetCurrentCharWeapon(kv.second, &ps.weapon);
            peds.push_back(ps);
        }
    } else {
        peds.reserve(partnerPeds.size());
        for (const auto& kv : partnerPeds) {
            const auto& e = kv.second;
            if (e.streamingModel != 0) ++streamPending;
            telem::PedSnap ps{};
            ps.netId = e.netId;
            ps.exists = iv::DoesCharExist(e.handle) ? 1 : 0;
            ps.vehNet = e.data.vehNetId;
            ps.combat = (e.data.flags & (NPF_IN_COMBAT | NPF_SHOOTING)) ? 1 : 0;
            ps.shooting = (e.data.flags & NPF_SHOOTING) ? 1 : 0;
            if (ps.exists) {
                iv::GetCharCoordinates(e.handle, &ps.x, &ps.y, &ps.z);
                iv::GetCharHealth(e.handle, &ps.hp);
                ps.dead = iv::IsCharDead(e.handle) ? 1 : 0;
                iv::GetCurrentCharWeapon(e.handle, &ps.weapon);
            } else {
                ps.x = e.data.posX; ps.y = e.data.posY; ps.z = e.data.posZ;
            }
            ps.dist = detail::Dist3D(lx, ly, lz, ps.x, ps.y, ps.z);
            peds.push_back(ps);
        }
    }

    // Collect active mission blips on both Host & Partner for exact objective diffing
    std::vector<telem::BlipSnap> blips;
    if (isHost) {
        std::unordered_set<iv::Blip> ownBlips;
        for (const auto& kv : remotes) {
            if (kv.second.blip != 0) ownBlips.insert(kv.second.blip);
            if (kv.second.coordBlip != 0) ownBlips.insert(kv.second.coordBlip);
        }
        static constexpr uint32_t kMissionSprites[] = { 0, 1, 2, 3, 4, 8, 27, 30, 56 };
        for (uint32_t sp : kMissionSprites) {
            iv::Blip b = iv::GetFirstBlipInfoId(sp);
            int guard = 0;
            while (iv::DoesBlipExist(b) && blips.size() < 4 && guard++ < 48) {
                if (ownBlips.find(b) == ownBlips.end() && iv::GetBlipInfoIdDisplay(b) != 0) {
                    Vec3Native bpos{};
                    int32_t col = 0;
                    iv::GetBlipCoords(b, &bpos);
                    iv::GetBlipColour(b, &col);
                    if (std::fabs(bpos.x) > 0.1f || std::fabs(bpos.y) > 0.1f) {
                        blips.push_back({ bpos.x, bpos.y, bpos.z, iv::GetBlipSprite(b), col });
                    }
                }
                b = iv::GetNextBlipInfoId(sp);
            }
        }
        Vec3Native washPos{};
        int32_t washColor = 0;
        if (FindCleanGetawayWashBlip(iv::GetMissionFlag(), !blips.empty(), washPos, washColor)) {
            blips.push_back({washPos.x, washPos.y, washPos.z, policy::MissionBlipPolicy::kCarWashSprite, washColor});
        }
    } else {
        for (iv::Blip b : syncedBlips) {
            if (!iv::DoesBlipExist(b) || blips.size() >= 4) continue;
            Vec3Native bpos{};
            int32_t col = 0;
            iv::GetBlipCoords(b, &bpos);
            iv::GetBlipColour(b, &col);
            blips.push_back({ bpos.x, bpos.y, bpos.z, iv::GetBlipSprite(b), col });
        }
    }

    iv::GetAllPedHandles(tmpPeds);
    iv::GetAllVehicleHandles(tmpVehs);
    const size_t syncedVeh = hooks.syncedVehicleCount ? hooks.syncedVehicleCount(isHost) : 0;
    const size_t syncedPed = hooks.syncedPedCount ? hooks.syncedPedCount(isHost) : 0;
    const bool cutActive   = hooks.cutsceneActive ? hooks.cutsceneActive() : false;
    telem::EmitFullSnapshot(
        net, localPed, isHost, localVehNet, localSeat, cutActive,
        static_cast<uint32_t>(tmpPeds.size()),
        static_cast<uint32_t>(tmpVehs.size()),
        static_cast<uint32_t>(syncedVeh),
        static_cast<uint32_t>(syncedPed),
        static_cast<uint32_t>(blips.size()),
        streamPending, counters, rems, vehs, peds, blips);
}

} // namespace worldtelem
} // namespace gciv
