#pragma once

// F10 Live Bug Report builder, extracted from world_sync.hpp so both stay
// reviewable. No dependency on world_sync.hpp (no circular include): the
// remote-player map and the scratch handle vectors are passed by reference and
// the counts/flags are computed by the caller, so WorldSync keeps a thin
// delegate with the original DumpBugReport method.

#include "../shared/protocol.hpp"
#include "config.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "remote_player_sync.hpp"
#include "vehicle_sync_helper.hpp"
#include "world_env_helpers.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gciv {
namespace bugreport {

inline void DumpBugReport(NetClient& net, const ClientConfig& cfg, uint32_t nowMs,
                          const std::string& userNote,
                          std::vector<iv::Ped>& tmpPeds, std::vector<iv::Vehicle>& tmpVehs,
                          const std::unordered_map<uint32_t, RemotePlayer>& remotes,
                          bool cutsceneActive, size_t syncedVehCount, size_t syncedPedCount,
                          const VehicleSyncHelper& vehicleSync,
                          const std::function<void(const std::string&)>& notify) {
    iv::Ped me = iv::GetLocalPlayerPed();
    float lx = 0, ly = 0, lz = 0;
    uint32_t myModel = 0, myHp = 0;
    bool inCar = false;
    uint32_t myVehNet = 0;
    if (iv::DoesCharExist(me)) {
        iv::GetCharCoordinates(me, &lx, &ly, &lz);
        iv::GetCharModel(me, &myModel);
        iv::GetCharHealth(me, &myHp);
        inCar = iv::IsCharInAnyCar(me);
        if (inCar) {
            iv::Vehicle v = 0;
            iv::StoreCarCharIsInNoSave(me, &v);
            myVehNet = vehicleSync.GetNetIdForLocalVehicle(v, net.IsHost());
        }
    }
    iv::GetAllPedHandles(tmpPeds);
    iv::GetAllVehicleHandles(tmpVehs);
    const bool isHost = net.IsHost();
    uint32_t visRemotes = 0;
    for (const auto& kv : remotes) {
        if (iv::DoesCharExist(kv.second.ped)) ++visRemotes;
    }
    GCIV_LOG("[BUG REPORT] note='%s' role=%s id=%u ep=%d ping=%ums pos=(%.1f,%.1f,%.1f) model=0x%08X hp=%u inCar=%d vehNet=%u miss=%d cut=%d clean=%d pools(peds=%u,vehs=%u) sync(vehs=%u,peds=%u) remotes=%u/%u",
             userNote.empty() ? "(no note)" : userNote.c_str(),
             isHost ? "HOST" : "PARTNER",
             net.GetLocalPlayerId(),
             IVHooks::Instance().GetCurrentEpisodeMemory(),
             net.GetPingMs(),
             lx, ly, lz, myModel, myHp, inCar ? 1 : 0, myVehNet,
             iv::GetMissionFlag() ? 1 : 0,
             cutsceneActive ? 1 : 0,
             cfg.cleanWorld ? 1 : 0,
             static_cast<unsigned>(tmpPeds.size()),
             static_cast<unsigned>(tmpVehs.size()),
             static_cast<unsigned>(syncedVehCount),
             static_cast<unsigned>(syncedPedCount),
             visRemotes,
             static_cast<unsigned>(remotes.size()));
    for (const auto& kv : remotes) {
        const RemotePlayer& rp = kv.second;
        float d = rp.hasState ? Math::Dist3D(lx, ly, lz, rp.state.posX, rp.state.posY, rp.state.posZ) : -1.0f;
        uint32_t age = rp.hasState ? (nowMs - rp.lastStateMs) : 0u;
        GCIV_LOG("[BUG REPORT]   peer id=%u '%s' host=%d hasState=%d age=%ums pos=(%.1f,%.1f,%.1f) dist=%.1f ped=%d exists=%d blip=%d cblip=%d model=0x%08X spawned=0x%08X stream=0x%08X veh=%u flags=0x%X",
                 rp.playerId, rp.username.c_str(), rp.isHost ? 1 : 0,
                 rp.hasState ? 1 : 0, age,
                 rp.state.posX, rp.state.posY, rp.state.posZ, d,
                 rp.ped, iv::DoesCharExist(rp.ped) ? 1 : 0,
                 rp.blip, rp.coordBlip,
                 rp.state.modelHash, rp.spawnedModel, rp.streamingModel,
                 rp.state.vehNetId, rp.state.flags);
    }
    if (net.IsConnected()) {
        // Send stats packet first
        CoopCmdPayload statsCmd{};
        statsCmd.kind  = static_cast<uint8_t>(CoopCmdKind::BugReport);
        statsCmd.x     = lx;
        statsCmd.y     = ly;
        statsCmd.z     = lz;
        statsCmd.netId = static_cast<uint32_t>(remotes.size());
        statsCmd.flag  = static_cast<uint8_t>(std::min<uint32_t>(visRemotes, 255u));
        std::snprintf(statsCmd.text, sizeof(statsCmd.text), "ep=%d p=%u v=%u sv=%u sp=%u m=%d ping=%u",
                      IVHooks::Instance().GetCurrentEpisodeMemory(),
                      static_cast<unsigned>(tmpPeds.size()),
                      static_cast<unsigned>(tmpVehs.size()),
                      static_cast<unsigned>(syncedVehCount),
                      static_cast<unsigned>(syncedPedCount),
                      iv::GetMissionFlag() ? 1 : 0,
                      net.GetPingMs());
        net.SendReliable(MsgType::CoopCmd, statsCmd);

        // Send full typed note in 58-byte chunks so nothing is cut off
        for (size_t off = 0; off < userNote.size(); off += 58) {
            CoopCmdPayload noteCmd{};
            noteCmd.kind  = static_cast<uint8_t>(CoopCmdKind::BugReport);
            noteCmd.x     = lx;
            noteCmd.y     = ly;
            noteCmd.z     = lz;
            noteCmd.netId = static_cast<uint32_t>(remotes.size());
            noteCmd.flag  = static_cast<uint8_t>(std::min<uint32_t>(visRemotes, 255u));
            std::string chunk = "NOTE: " + userNote.substr(off, 58);
            std::strncpy(noteCmd.text, chunk.c_str(), sizeof(noteCmd.text) - 1);
            net.SendReliable(MsgType::CoopCmd, noteCmd);
        }
    }
    notify(userNote.empty() ? "Bug report sent! (F10)" : ("Bug report sent: " + userNote.substr(0, 40)));
}

} // namespace bugreport
} // namespace gciv