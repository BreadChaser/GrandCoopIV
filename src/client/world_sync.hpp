#pragma once

#include "char_studio.hpp"
#include "combat_coop_helper.hpp"
#include "config.hpp"
#include "cutscene_sync.hpp"
#include "deep_telemetry.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "ped_sync_helper.hpp"
#include "script_env_sync.hpp"
#include "vehicle_sync_helper.hpp"
#include "world_env_helpers.hpp"
#include "remote_player_sync.hpp"
#include "world_sync_ext.hpp"
#include "world_telemetry.hpp"
#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gciv {

class WorldSync {
public:
    using ToastFn = std::function<void(const std::string&)>;

    WorldSync() {
        VehicleSyncHelper::Hooks vhooks;
        vhooks.allocNetId = [this]() { return nextNetId_++; };
        vhooks.collectAnchors = [this](std::vector<policy::EntityPriorityRanker::PlayerAnchor>& out) {
            CollectPlayerAnchors(out);
        };
        vhooks.hasRemotePlayers = [this]() { return !remoteSync_.Players().empty(); };
        vhooks.suppressExplosionAt = [this](float x, float y, float z, uint32_t nowMs) {
            explosionHelper_.SuppressAt(x, y, z, nowMs);
        };
        vhooks.deepCounters = &deepCounters_;
        vehicleSync_.Configure(std::move(vhooks));

        PedSyncHelper::Hooks phooks;
        phooks.allocNetId = [this]() { return nextNetId_++; };
        phooks.collectAnchors = [this](std::vector<policy::EntityPriorityRanker::PlayerAnchor>& out) {
            CollectPlayerAnchors(out);
        };
        phooks.collectRemotePeds = [this](std::unordered_set<iv::Ped>& keep) {
            for (const auto& kv : remoteSync_.Players()) {
                if (kv.second.ped != 0) keep.insert(kv.second.ped);
            }
        };
        phooks.netIdForHostVehHandle = [this](iv::Vehicle veh) {
            return vehicleSync_.NetIdForHostHandle(veh);
        };
        phooks.vehicleByNetId = [this](uint32_t netId) {
            return vehicleSync_.GetLocalVehicleByNetId(netId, false);
        };
        phooks.deepCounters = &deepCounters_;
        pedSync_.Configure(std::move(phooks));

        cutscene_.Configure(
            [this](iv::Vehicle veh) { return vehicleSync_.AllocateHostVehNetId(veh); },
            [this](float x, float y, float z, uint32_t vehNetId, int8_t seatIdx, uint32_t nowMs) {
                BeginFadeRegroup(x, y, z, vehNetId, seatIdx, nowMs);
            },
            [this](const std::string& msg) { Notify(msg); },
            [this]() { fadeRegroup_.SetActive(false); },
            [this]() -> HostCutsceneProbeState {
                const RemotePlayer* host = GetHostRemotePlayer();
                if (!host || !host->hasState) return HostCutsceneProbeState::Unknown;
                return (host->state.flags & PF_IN_CUTSCENE)
                           ? HostCutsceneProbeState::InCutscene
                           : HostCutsceneProbeState::NotInCutscene;
            });
        combatHelper_.Configure(MakeCombatHooks());
        RemotePlayerSync::Hooks rhooks;
        rhooks.getLocalVehicleByNetId = [this](uint32_t netId, bool isHost) {
            return GetLocalVehicleByNetId(netId, isHost);
        };
        rhooks.cutsceneActive = [this]() { return IsCutsceneActive(); };
        rhooks.deepCounters   = &deepCounters_;
        remoteSync_.Configure(std::move(rhooks));
    }

    CombatCoopHooks MakeCombatHooks() {
        CombatCoopHooks hooks;
        hooks.hostCutsceneActive = [this]() { return cutscene_.HostActive(); };
        hooks.partnerInCutscene  = [this]() { return cutscene_.PartnerIn(); };
        hooks.fadeRegroupActive  = [this]() { return fadeRegroup_.Active(); };
        hooks.remotePlayerCount  = [this]() { return remoteSync_.Players().size(); };
        hooks.collectRemotePeds  = [this](std::vector<iv::Ped>& out) {
            for (const auto& kv : remoteSync_.Players()) {
                if (kv.second.ped != 0) out.push_back(kv.second.ped);
            }
        };
        hooks.getHostStatePos = [this](float& x, float& y, float& z) {
            const RemotePlayer* host = GetHostRemotePlayer();
            if (!host || !host->hasState) return false;
            x = host->state.posX; y = host->state.posY; z = host->state.posZ;
            return true;
        };
        hooks.notify = [this](const std::string& msg) { Notify(msg); };
        hooks.beginFadeRegroup = [this](float x, float y, float z, uint32_t vehNetId,
                                        int8_t seatIdx, uint32_t nowMs) {
            BeginFadeRegroup(x, y, z, vehNetId, seatIdx, nowMs);
        };
        return hooks;
    }

    void SetToastCallback(ToastFn fn) { toastFn_ = std::move(fn); }

    void ResetAll() {
        remoteSync_.Cleanup();
        vehicleSync_.ResetAll();
        pedSync_.ResetAll();
        missionBlips_.Cleanup();

        cutscene_.Reset();
        if (fadeRegroup_.Active() || !iv::IsScreenFadedIn()) {
            iv::DoScreenFadeIn(250);
            iv::SetPlayerControl(iv::GetPlayerId(), true);
            fadeRegroup_.SetActive(false);
        }
        iv::SetCarDensityMultiplier(1.0f);
        iv::SetRandomCarDensityMultiplier(1.0f);
        iv::SetParkedCarDensityMultiplier(1.0f);
        iv::SetPedDensityMultiplier(1.0f);
        iv::SetScenarioPedDensityMultiplier(1.0f, 1.0f);
        hasWorldState_ = false;
        iv::ReleaseWeather();
        iv::ReleaseTimeOfDay();
        explosionHelper_.Reset();
        radioHelper_.Reset();
        wantedGuard_.Clear();
        combatHelper_.Reset();
        ScriptEnvSync::Instance().ResetSession();
    }

    // --- Roster Events ---
    void OnPlayerJoin(const PlayerJoinPayload& p, uint32_t localId) {
        if (p.playerId == 0 || p.playerId == localId) return;
        char nameBuf[33] = {};
        std::memcpy(nameBuf, p.username, 32);
        std::string newName = nameBuf[0] ? nameBuf : ("Player " + std::to_string(p.playerId));
        // Evict any stale ghost entry with the same username (e.g. if PlayerLeave was missed during pause)
        for (auto it = remoteSync_.Players().begin(); it != remoteSync_.Players().end(); ) {
            if (it->first != p.playerId && !it->second.username.empty() && it->second.username == newName) {
                GCIV_LOG("WorldSync: Evicting stale ghost clone id=%u ('%s') replaced by id=%u",
                         it->first, it->second.username.c_str(), p.playerId);
                remoteSync_.DestroyVisuals(it->second);
                it = remoteSync_.Players().erase(it);
            } else {
                ++it;
            }
        }
        auto& rp = remoteSync_.Players()[p.playerId];
        rp.playerId = p.playerId;
        rp.username = newName;
        rp.isHost   = (p.isHost != 0);
        rp.episode  = p.episode;
        Notify(rp.username + " joined the co-op session.");
        GCIV_LOG("WorldSync: PlayerJoin id=%u name='%s' host=%d", rp.playerId, rp.username.c_str(), rp.isHost ? 1 : 0);
    }

    void OnPlayerLeave(uint32_t playerId) {
        auto it = remoteSync_.Players().find(playerId);
        if (it == remoteSync_.Players().end()) return;
        std::string name = it->second.username;
        remoteSync_.DestroyVisuals(it->second);
        remoteSync_.Players().erase(it);
        Notify(name + " left the session.");
    }

    void OnRoleUpdate(uint32_t newHostId) {
        for (auto& kv : remoteSync_.Players()) {
            kv.second.isHost = (kv.first == newHostId);
            if (iv::DoesBlipExist(kv.second.blip)) {
                iv::ChangeBlipColour(kv.second.blip, kv.second.isHost ? 5 : 3);
            }
        }
        // Clear old partner-side caches if becoming Host
        if (newHostId != 0) {
            missionBlips_.Cleanup();
        }
    }

    // --- Incoming Gameplay Packets ---
    void OnPlayerState(const PlayerStatePayload& ps, uint32_t localId, uint32_t nowMs) {
        if (ps.playerId == 0 || ps.playerId == localId) return;
        if (!policy::WireSanitizer::IsValidWorldPos(ps.posX, ps.posY, ps.posZ)) {
            GCIV_LOG("WorldSync: Dropped PlayerState id=%u with invalid world pos", ps.playerId);
            return;
        }
        PlayerStatePayload sp = ps;
        if (!policy::WireSanitizer::IsValidVelocity(sp.velX, sp.velY, sp.velZ)) {
            sp.velX = 0.0f; sp.velY = 0.0f; sp.velZ = 0.0f;
        }
        sp.heading = policy::WireSanitizer::SanitizeFinite(sp.heading, 0.0f, -360.0f, 360.0f);
        sp.aimX    = policy::WireSanitizer::SanitizeFinite(sp.aimX, 0.0f, -12000.0f, 12000.0f);
        sp.aimY    = policy::WireSanitizer::SanitizeFinite(sp.aimY, 0.0f, -12000.0f, 12000.0f);
        sp.aimZ    = policy::WireSanitizer::SanitizeFinite(sp.aimZ, 0.0f, -500.0f, 4000.0f);

        auto& rp = remoteSync_.Players()[sp.playerId];
        if (rp.playerId == 0) {
            rp.playerId = sp.playerId;
            rp.username = "Player " + std::to_string(sp.playerId);
        }
        rp.state       = sp;
        rp.hasState    = true;
        rp.lastStateMs = nowMs;
        rp.episode     = sp.episode;
        if (!rp.loggedFirstState) {
            rp.loggedFirstState = true;
            GCIV_LOG("WorldSync: First PlayerState id=%u '%s' pos=(%.1f,%.1f,%.1f) model=0x%08X veh=%u flags=0x%X",
                     rp.playerId, rp.username.c_str(), sp.posX, sp.posY, sp.posZ,
                     sp.modelHash, sp.vehNetId, sp.flags);
        }

        ext::RemotePlayerPose pose{};
        pose.posX    = sp.posX;
        pose.posY    = sp.posY;
        pose.posZ    = sp.posZ;
        pose.velX    = sp.velX;
        pose.velY    = sp.velY;
        pose.velZ    = sp.velZ;
        pose.heading = sp.heading;
        rp.poses.Push(pose, nowMs);
    }

    void OnWorldState(const WorldStatePayload& ws, bool isHost, uint32_t nowMs) {
        if (isHost) return;
        lastWorldState_ = ws;
        hasWorldState_  = true;

        // Apply weather immediately
        iv::ForceWeatherNow(ws.weather);

        // Apply time of day if drifted by more than 1 minute
        uint32_t curH = 0, curM = 0;
        iv::GetTimeOfDay(&curH, &curM);
        if (curH != ws.hour || std::abs(static_cast<int>(curM) - static_cast<int>(ws.minute)) > 1) {
            iv::SetTimeOfDay(ws.hour, ws.minute);
        }

        // Apply wanted level if different (guarded: never during cutscenes and
        // never right after a local clear, so stars do not flicker back)
        iv::Player pid = iv::GetPlayerId();
        uint32_t curWanted = 0;
        iv::StoreWantedLevel(pid, &curWanted);
        const bool inCutscene = cutscene_.AnyActive();
        if (wantedGuard_.ShouldApplyHostWanted(ws.wantedLevel,
                                               static_cast<uint8_t>(curWanted),
                                               inCutscene, nowMs)) {
            if (ws.wantedLevel == 0) {
                iv::ClearWantedLevel(pid);
            } else {
                iv::AlterWantedLevelNoDrop(pid, ws.wantedLevel);
                iv::ApplyWantedLevelChangeNow(pid);
            }
        }

        // Sync mission blips cleanly
        missionBlips_.Sync(ws);
    }

    void OnVehicleBatch(const VehicleBatchPayload& batch, uint32_t senderId, uint32_t localId, bool isHost, uint32_t nowMs) {
        vehicleSync_.OnVehicleBatch(batch, senderId, localId, isHost, nowMs, cutscene_.PartnerIn());
    }

    void OnPedBatch(const PedBatchPayload& batch, bool isHost, uint32_t nowMs) {
        pedSync_.OnPedBatch(batch, isHost, nowMs, cutscene_.PartnerIn());
    }

    void OnBulletShot(const BulletShotPayload& bs, uint32_t localId) {
        if (bs.shooterPlayerId == localId) return;
        if (!policy::WireSanitizer::IsValidWorldPos(bs.fromX, bs.fromY, bs.fromZ) ||
            !policy::WireSanitizer::IsValidWorldPos(bs.toX, bs.toY, bs.toZ)) {
            GCIV_LOG("WorldSync: Dropped BulletShot with invalid coords");
            return;
        }
        iv::FireSingleBullet(bs.fromX, bs.fromY, bs.fromZ, bs.toX, bs.toY, bs.toZ, 1);
        auto it = remoteSync_.Players().find(bs.shooterPlayerId);
        if (it != remoteSync_.Players().end()) {
            RemotePlayer& rp = it->second;
            if (iv::DoesCharExist(rp.ped) && !iv::IsCharInAnyCar(rp.ped)) {
                uint32_t now = GetTickCount();
                if (now - rp.lastTaskMs >= 150u) {
                    rp.lastTaskMs = now;
                    iv::TaskShootAtCoord(rp.ped, bs.toX, bs.toY, bs.toZ, 260u, 3u);
                }
            }
        }
    }

    void OnEntityDamage(const EntityDamagePayload& dmg, bool isHost) {
        if (!isHost || dmg.targetNetId == 0 || dmg.damage <= 0) return;

        if (dmg.isVehicle) {
            auto it = vehicleSync_.HostVehNetToHandle().find(dmg.targetNetId);
            if (it != vehicleSync_.HostVehNetToHandle().end() && iv::DoesVehicleExist(it->second)) {
                iv::Vehicle v = it->second;
                uint32_t curHp = 0;
                iv::GetCarHealth(v, &curHp);
                int newHp = static_cast<int>(curHp) - static_cast<int>(dmg.damage);
                if (newHp <= 0) {
                    iv::SetCarHealth(v, 0);
                    iv::SetEngineHealth(v, -100.0f);
                    iv::ExplodeCar(v, true, false);
                } else {
                    iv::SetCarHealth(v, static_cast<uint32_t>(newHp));
                    float curEh = iv::GetEngineHealth(v);
                    if (curEh > static_cast<float>(newHp)) {
                        iv::SetEngineHealth(v, static_cast<float>(newHp));
                    }
                }
            }
        } else {
            auto it = pedSync_.HostPedNetToHandle().find(dmg.targetNetId);
            if (it != pedSync_.HostPedNetToHandle().end() && iv::DoesCharExist(it->second)) {
                iv::Ped p = it->second;
                if (!iv::IsCharDead(p)) {
                    uint32_t hitPts = static_cast<uint32_t>(std::max<int16_t>(dmg.damage, 1));
                    if (dmg.isHeadshot) hitPts = std::max<uint32_t>(hitPts, 200u);
                    iv::DamageChar(p, hitPts, false);
                }
            }
        }
    }

    void OnCutsceneEvent(const CutsceneEventPayload& ce, bool isHost, const ClientConfig& cfg,
                         CharStudio& studio, uint32_t nowMs) {
        if (isHost) return;
        cutscene_.OnEvent(ce, cfg, studio, nowMs);
    }

    // Smooth fade regroup (with hard 2.5s timeout so screen NEVER stays faded out)
    void BeginFadeRegroup(float x, float y, float z, uint32_t vehNetId, int8_t seatIdx, uint32_t nowMs) {
        fadeRegroup_.Begin(x, y, z, vehNetId, seatIdx, nowMs);
    }

    // --- Main Per-Tick Update ---
    void Tick(uint32_t nowMs, float dt, NetClient& net, CharStudio& studio, const ClientConfig& cfg) {
        if (!net.IsConnected()) return;

        iv::Ped localPed = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(localPed)) return;

        const bool isHost = net.IsHost();

        // 1. Update smooth fade regroup state machine (if active)
        fadeRegroup_.Tick(nowMs, localPed,
            [this](uint32_t netId) { return GetLocalVehicleByNetId(netId, false); });
        telem::TickFrameStats(deepCounters_, nowMs, localPed, net);

        // 2. Broadcast local player state at 20 Hz
        if (nowMs - lastPlayerSendMs_ >= 50) {
            lastPlayerSendMs_ = nowMs;
            SendLocalPlayerState(nowMs, localPed, net, isHost);
        }

        // 3. Replicate local gunshots as BulletShot events (throttled ~12 Hz)
        if (iv::IsCharShooting(localPed) && (nowMs - lastShotSentMs_ >= 80)) {
            lastShotSentMs_ = nowMs;
            SendLocalBulletShot(localPed, net);
        }

        // 4. Update all remote players & floating nametags
        remoteSync_.Update(nowMs, dt, localPed, studio, net, isHost);

        // 5. Explosion probe/relay + shared vehicle radio sync (Host and Partner)
        explosionHelper_.TickLocalExplosionProbe(nowMs, localPed, net.GetLocalPlayerId(), net);
        radioHelper_.TickSharedRadioSync(nowMs, localPed, net,
            [this, isHost](iv::Vehicle veh) { return GetNetIdForLocalVehicle(veh, isHost); });

        // 6. Role-specific world sync
        if (isHost) {
            TickHost(nowMs, dt, localPed, net);
        } else {
            TickPartner(nowMs, dt, localPed, net, studio, cfg);
        }

        // 7. Periodic 3s world snapshot telemetry (+ optional 2.5s deep per-entity stream in dev builds)
        if (nowMs - lastSyncTelemMs_ >= 3000) {
            lastSyncTelemMs_ = nowMs;
            SendSyncTelemetry(localPed, net);
        }
#ifdef GCIV_DEV_TELEMETRY
        if (nowMs - lastDeepTelemMs_ >= 2500) {
            lastDeepTelemMs_ = nowMs;
            SendDeepTelemetry(nowMs, localPed, net);
        }
#endif
    }

    // --- Accessors for PartnerRide & HudMenu ---
    iv::Vehicle GetLocalVehicleByNetId(uint32_t netId, bool isHost) const {
        return vehicleSync_.GetLocalVehicleByNetId(netId, isHost);
    }

    uint32_t GetNetIdForLocalVehicle(iv::Vehicle veh, bool isHost) const {
        return vehicleSync_.GetNetIdForLocalVehicle(veh, isHost);
    }

    // Register a Host-spawned Wingman vehicle so it gets prioritized in VehicleBatch
    uint32_t RegisterHostWingmanVehicle(iv::Vehicle veh, uint32_t ownerPlayerId) {
        return vehicleSync_.RegisterWingmanVehicle(veh, ownerPlayerId);
    }

    const RemotePlayer* GetHostRemotePlayer() const {
        for (const auto& kv : remoteSync_.Players()) {
            if (kv.second.isHost) return &kv.second;
        }
        return nullptr;
    }

    const std::unordered_map<uint32_t, RemotePlayer>& GetRemotePlayers() const { return remoteSync_.Players(); }
    const WorldStatePayload& GetLastWorldState() const { return lastWorldState_; }
    bool HasWorldState() const { return hasWorldState_; }

    // True while any story cutscene is running (host-driven, partner-driven,
    // or a local cutscene that has loaded but not finished). The HUD uses this
    // to hide co-op elements over cutscenes.
    bool IsCutsceneActive() const {
        return cutscene_.IsCutsceneActive();
    }
    bool IsPartnerWaitingToSkipCutscene() const {
        return cutscene_.IsPartnerWaitingToSkipCutscene();
    }
    bool IsPartnerWaitingForHostCutscene() const {
        return cutscene_.IsPartnerWaitingForHostCutscene();
    }

    size_t GetSyncedVehicleCount(bool isHost) const {
        return vehicleSync_.Count(isHost);
    }
    size_t GetSyncedPedCount(bool isHost) const {
        return pedSync_.Count(isHost);
    }

    // --- Clear-wanted broadcast & extended CoopCmd dispatch ---
    void ClearWantedAll(NetClient& net, uint32_t nowMs) {
        ext::BroadcastClearWanted(net, nowMs, wantedGuard_);
    }

    void OnSysSyncCmd(const char* sysPayload, const CoopCmdPayload& cmd, bool isHost) {
        if (isHost) return;
        if (sysPayload && std::strncmp(sysPayload, "VDO:", 4) == 0) {
            unsigned vehNetId = 0, maskHex = 0;
            if (std::sscanf(sysPayload + 4, "%u:%X", &vehNetId, &maskHex) == 2 && vehNetId != 0) {
                vehicleSync_.ApplySysDoorMask(vehNetId, maskHex);
            }
            return;
        }
        if (sysPayload && std::strncmp(sysPayload, "VWN:", 4) == 0) {
            unsigned vehNetId = 0, maskHex = 0;
            if (std::sscanf(sysPayload + 4, "%u:%X", &vehNetId, &maskHex) == 2 && vehNetId != 0) {
                vehicleSync_.ApplySysWindowMask(vehNetId, maskHex);
            }
            return;
        }
        ScriptEnvSync::Instance().ApplyOnPartner(sysPayload, cmd, cutscene_.PartnerIn());
    }

    // F10 Live Bug Report: dump local + remote + pool diagnostics + user note to client log & server log
    void DumpBugReport(NetClient& net, const ClientConfig& cfg, uint32_t nowMs, const std::string& userNote = "") {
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
                myVehNet = GetNetIdForLocalVehicle(v, net.IsHost());
            }
        }
        iv::GetAllPedHandles(tmpPeds_);
        iv::GetAllVehicleHandles(tmpVehs_);
        const bool isHost = net.IsHost();
        uint32_t visRemotes = 0;
        for (const auto& kv : remoteSync_.Players()) {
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
                 IsCutsceneActive() ? 1 : 0,
                 cfg.cleanWorld ? 1 : 0,
                 static_cast<unsigned>(tmpPeds_.size()),
                 static_cast<unsigned>(tmpVehs_.size()),
                 static_cast<unsigned>(GetSyncedVehicleCount(isHost)),
                 static_cast<unsigned>(GetSyncedPedCount(isHost)),
                 visRemotes,
                 static_cast<unsigned>(remoteSync_.Players().size()));
        for (const auto& kv : remoteSync_.Players()) {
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
            statsCmd.netId = static_cast<uint32_t>(remoteSync_.Players().size());
            statsCmd.flag  = static_cast<uint8_t>(std::min<uint32_t>(visRemotes, 255u));
            std::snprintf(statsCmd.text, sizeof(statsCmd.text), "ep=%d p=%u v=%u sv=%u sp=%u m=%d ping=%u",
                          IVHooks::Instance().GetCurrentEpisodeMemory(),
                          static_cast<unsigned>(tmpPeds_.size()),
                          static_cast<unsigned>(tmpVehs_.size()),
                          static_cast<unsigned>(GetSyncedVehicleCount(isHost)),
                          static_cast<unsigned>(GetSyncedPedCount(isHost)),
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
                noteCmd.netId = static_cast<uint32_t>(remoteSync_.Players().size());
                noteCmd.flag  = static_cast<uint8_t>(std::min<uint32_t>(visRemotes, 255u));
                std::string chunk = "NOTE: " + userNote.substr(off, 58);
                std::strncpy(noteCmd.text, chunk.c_str(), sizeof(noteCmd.text) - 1);
                net.SendReliable(MsgType::CoopCmd, noteCmd);
            }
        }
        Notify(userNote.empty() ? "Bug report sent! (F10)" : ("Bug report sent: " + userNote.substr(0, 40)));
    }

    void OnCoopCmdExt(const CoopCmdPayload& cmd, uint32_t senderId, NetClient& net, uint32_t nowMs) {
        auto kind = static_cast<CoopCmdKind>(cmd.kind);
        switch (kind) {
            case CoopCmdKind::ExplosionSync: {
                if (senderId == net.GetLocalPlayerId()) return;
                if (!policy::WireSanitizer::IsValidWorldPos(cmd.x, cmd.y, cmd.z)) {
                    GCIV_LOG("WorldSync: Dropped ExplosionSync with invalid coords");
                    return;
                }
                explosionHelper_.ApplyRemoteExplosion(senderId, cmd.x, cmd.y, cmd.z,
                                                      cmd.flag, nowMs);
                break;
            }
            case CoopCmdKind::ClearWanted: {
                if (senderId == net.GetLocalPlayerId()) return;
                ext::OnClearWantedCmd(wantedGuard_, nowMs);
                break;
            }
            case CoopCmdKind::RadioSync: {
                if (senderId == net.GetLocalPlayerId()) return;
                bool isHost = net.IsHost();
                radioHelper_.OnRemoteStation(cmd.netId, cmd.flag,
                    [this, isHost](iv::Vehicle veh) { return GetNetIdForLocalVehicle(veh, isHost); },
                    nowMs);
                break;
            }
            default:
                break;
        }
    }

private:
    void Notify(const std::string& msg) {
        if (toastFn_) toastFn_(msg);
    }

    // Priority anchors for Host entity batches: the Host plus every connected
    // remote player, so sync priority follows where the humans actually are.
    void CollectPlayerAnchors(std::vector<policy::EntityPriorityRanker::PlayerAnchor>& out) const {
        out.clear();
        out.reserve(remoteSync_.Players().size() + 1);
        for (const auto& kv : remoteSync_.Players()) {
            if (kv.second.hasState) {
                out.push_back({ kv.second.state.posX, kv.second.state.posY, kv.second.state.posZ });
            }
        }
    }

    void ComputeAimTarget(iv::Ped ped, float& outX, float& outY, float& outZ) {
        iv::Camera cam = 0;
        iv::GetGameCam(&cam);
        if (cam != 0) {
            float cx = 0, cy = 0, cz = 0;
            float rx = 0, ry = 0, rz = 0;
            iv::GetCamPos(cam, &cx, &cy, &cz);
            iv::GetCamRot(cam, &rx, &ry, &rz);
            constexpr float kD2R = 0.017453292519943295f;
            float p = rx * kD2R, y = rz * kD2R;
            float cp = std::cos(p);
            outX = cx + (-std::sin(y) * cp) * 60.0f;
            outY = cy + ( std::cos(y) * cp) * 60.0f;
            outZ = cz + ( std::sin(p))      * 60.0f;
            return;
        }
        iv::GetOffsetFromCharInWorldCoords(ped, 0.0f, 40.0f, 0.5f, &outX, &outY, &outZ);
    }

    void SendLocalPlayerState(uint32_t nowMs, iv::Ped localPed, NetClient& net, bool isHost) {
        PlayerStatePayload ps{};
        ps.playerId    = net.GetLocalPlayerId();
        ps.timestampMs = nowMs;

        iv::GetCharModel(localPed, &ps.modelHash);
        iv::GetCurrentCharWeapon(localPed, &ps.weaponHash);
        iv::GetCharCoordinates(localPed, &ps.posX, &ps.posY, &ps.posZ);
        iv::GetCharVelocity(localPed, &ps.velX, &ps.velY, &ps.velZ);
        iv::GetCharHeading(localPed, &ps.heading);
        ComputeAimTarget(localPed, ps.aimX, ps.aimY, ps.aimZ);

        uint32_t hp = 200, arm = 0;
        iv::GetCharHealth(localPed, &hp);
        iv::GetCharArmour(localPed, &arm);
        ps.health  = static_cast<int16_t>(std::min<uint32_t>(hp, 30000));
        ps.armor   = static_cast<int16_t>(std::min<uint32_t>(arm, 30000));
        ps.episode = static_cast<uint8_t>(IVHooks::Instance().GetCurrentEpisodeMemory());

        uint32_t flags = PF_NONE;
        if (iv::IsCharDead(localPed))         flags |= PF_DEAD;
        if (iv::IsCharDucking(localPed))      flags |= PF_DUCKING;
        if (iv::IsCharShooting(localPed))     flags |= PF_SHOOTING;
        if (iv::IsCharInAir(localPed))        flags |= PF_JUMPING;
        if (iv::IsCharInMeleeCombat(localPed))flags |= PF_MELEE;
        if (iv::IsPlayerTargettingAnything(iv::GetPlayerId())) flags |= PF_AIMING;
        if (cutscene_.AnyActive()) flags |= PF_IN_CUTSCENE;

        float speed = 0.0f;
        iv::GetCharSpeed(localPed, &speed);
        if (speed > 4.2f)      flags |= PF_ON_FOOT_SPRINT;
        else if (speed > 1.8f) flags |= PF_ON_FOOT_RUN;

        ps.vehNetId  = 0;
        ps.seatIndex = -1;
        const bool inVeh = iv::IsCharInAnyCar(localPed);
        if (inVeh) {
            flags |= PF_IN_VEHICLE;
            iv::Vehicle veh = 0;
            iv::StoreCarCharIsInNoSave(localPed, &veh);
            if (iv::DoesVehicleExist(veh)) {
                ps.vehNetId = isHost ? vehicleSync_.AllocateHostVehNetId(veh) : GetNetIdForLocalVehicle(veh, false);
                iv::Ped drv = 0;
                iv::GetDriverOfCar(veh, &drv);
                if (drv == localPed) {
                    ps.seatIndex = -1;
                } else {
                    uint32_t maxP = 0;
                    iv::GetMaximumNumberOfPassengers(veh, &maxP);
                    for (uint32_t s = 0; s < std::min<uint32_t>(maxP, 8); ++s) {
                        iv::Ped occ = 0;
                        iv::GetCharInCarPassengerSeat(veh, s, &occ);
                        if (occ == localPed) {
                            ps.seatIndex = static_cast<int8_t>(s);
                            break;
                        }
                    }
                }
            }
        }
        if (!inVeh && iv::IsPedInCover(localPed)) flags |= PF_IN_COVER;
        ps.flags = flags;
        net.SendUnreliable(MsgType::PlayerState, ps);
    }

    void SendLocalBulletShot(iv::Ped localPed, NetClient& net) {
        BulletShotPayload bs{};
        bs.shooterPlayerId = net.GetLocalPlayerId();
        iv::GetCurrentCharWeapon(localPed, &bs.weaponHash);
        iv::GetOffsetFromCharInWorldCoords(localPed, 0.15f, 0.65f, 0.45f, &bs.fromX, &bs.fromY, &bs.fromZ);
        ComputeAimTarget(localPed, bs.toX, bs.toY, bs.toZ);
        net.SendUnreliable(MsgType::BulletShot, bs);
    }

    // --- HOST TICK ---
    void TickHost(uint32_t nowMs, float dt, iv::Ped localPed, NetClient& net) {
        // 0. Drain captured mission script IPL / cutscene room / scene loads and relay to Partners
        float hlx = 0, hly = 0, hlz = 0;
        iv::GetCharCoordinates(localPed, &hlx, &hly, &hlz);
        ScriptEnvSync::Instance().TickHost(nowMs, net, hlx, hly, hlz);

        // 1. Update Partner-owned vehicles smoothly on Host (e.g. Partner driving Wingman car)
        vehicleSync_.UpdateSyncedVehiclesKinematics(nowMs, dt, localPed, net.GetLocalPlayerId(), true);

        // 2. Broadcast WorldState at 2 Hz
        if (nowMs - lastWorldSendMs_ >= 500) {
            lastWorldSendMs_ = nowMs;
            SendHostWorldState(nowMs, net);
        }

        // 3. Broadcast VehicleBatch at 20 Hz
        if (nowMs - lastVehSendMs_ >= 50) {
            lastVehSendMs_ = nowMs;
            vehicleSync_.SendHostVehicleBatch(nowMs, localPed, net);
        }

        // 4. Broadcast PedBatch at 15 Hz
        if (nowMs - lastPedSendMs_ >= 66) {
            lastPedSendMs_ = nowMs;
            pedSync_.SendHostPedBatch(nowMs, localPed, net);
        }

        // 5. Cutscene start / stop monitor (debounced so multi-part cutscenes never flicker stop/start)
        cutscene_.TickHostMonitor(nowMs, localPed, net);

        // 6. Co-op +0.8x mission enemy scaling (spawns matching reinforcements when Partner is connected)
        combatHelper_.TickHostEnemyScaling(nowMs, localPed);

        // 7. Open/shut car door/hood/trunk sync (throttled 700ms, closest 6 vehicles within 65m)
        vehicleSync_.PollHostVehicleOpenDoors(nowMs, hlx, hly, hlz, net);

        // 8. Shattered vehicle window sync (throttled 350ms, closest 6 vehicles within 65m)
        vehicleSync_.PollHostVehicleWindows(nowMs, hlx, hly, hlz, net);
    }

    void SendHostWorldState(uint32_t nowMs, NetClient& net) {
        WorldStatePayload ws{};
        ws.timestampMs = nowMs;
        uint32_t w = 0, h = 12, m = 0, wanted = 0;
        iv::GetCurrentWeather(&w);
        iv::GetTimeOfDay(&h, &m);
        iv::StoreWantedLevel(iv::GetPlayerId(), &wanted);
        ws.weather     = static_cast<uint8_t>(w);
        ws.hour        = static_cast<uint8_t>(h % 24);
        ws.minute      = static_cast<uint8_t>(m % 60);
        ws.wantedLevel = static_cast<uint8_t>(std::min<uint32_t>(wanted, 6));
        ws.episode     = static_cast<uint8_t>(IVHooks::Instance().GetCurrentEpisodeMemory());
        ws.inMission   = iv::GetMissionFlag() ? 1 : 0;

        std::string hint = ws.inMission ? "Story Mission Active" : "Free Roam";
        if (cutscene_.HostActive() && !cutscene_.HostName().empty()) {
            hint = "Cutscene: " + cutscene_.HostName();
        }
        std::strncpy(ws.missionHint, hint.c_str(), sizeof(ws.missionHint) - 1);

        // Collect active mission/objective blips (exclude our own remote player blips)
        std::unordered_set<iv::Blip> ownBlips;
        for (const auto& kv : remoteSync_.Players()) {
            if (kv.second.blip != 0) ownBlips.insert(kv.second.blip);
            if (kv.second.coordBlip != 0) ownBlips.insert(kv.second.coordBlip);
        }

        uint8_t count = 0;
        static constexpr uint32_t kMissionSprites[] = { 0, 1, 2, 3, 4, 8, 27, 30, 56 };
        for (uint32_t sp : kMissionSprites) {
            iv::Blip b = iv::GetFirstBlipInfoId(sp);
            int guard = 0;
            while (iv::DoesBlipExist(b) && count < MAX_SYNCED_BLIPS && guard++ < 64) {
                if (ownBlips.find(b) == ownBlips.end() && iv::GetBlipInfoIdDisplay(b) != 0) {
                    Vec3Native pos{};
                    int32_t col = 0;
                    iv::GetBlipCoords(b, &pos);
                    iv::GetBlipColour(b, &col);
                    if (std::fabs(pos.x) > 0.1f || std::fabs(pos.y) > 0.1f) {
                        bool dup = false;
                        for (uint8_t k = 0; k < count; ++k) {
                            if (Math::Dist3D(ws.blips[k].x, ws.blips[k].y, ws.blips[k].z,
                                             pos.x, pos.y, pos.z) < 2.0f) {
                                dup = true;
                                break;
                            }
                        }
                        if (!dup) {
                            auto& dst = ws.blips[count++];
                            dst.x         = pos.x;
                            dst.y         = pos.y;
                            dst.z         = pos.z;
                            dst.color     = static_cast<uint8_t>(col & 0xFF);
                            dst.sprite    = static_cast<uint8_t>(iv::GetBlipSprite(b) & 0xFF);
                            dst.isMission = (ws.inMission || sp == 0 || sp == 8) ? 1 : 0;
                        }
                    }
                }
                b = iv::GetNextBlipInfoId(sp);
            }
        }
        ws.blipCount = count;
        lastWorldState_ = ws;
        hasWorldState_  = true;
        net.SendUnreliable(MsgType::WorldState, ws);
    }

    // --- PARTNER TICK ---
    void TickPartner(uint32_t nowMs, float dt, iv::Ped localPed, NetClient& net, CharStudio& studio, const ClientConfig& cfg) {
        ScriptEnvSync::Instance().SetCaptureEnabled(false);
        // 0. Crash-free Partner cutscene playback state machine:
        //    Stage 1: swap to Story Protagonist ("player") so CCutsceneMgr wardrobe copy never crashes
        //    Stage 2: InitCutscene(name) once protagonist ped is settled
        //    Stage 3: wait for HasCutsceneLoaded() -> StartCutscene() + fade in
        //    Stage 4: playing (pause ambient/synced entity spawning so nothing fights CCutsceneMgr)
        //    Stage 5: finished locally -> waiting for Host CutsceneEvent(active=0)
        if (cutscene_.PartnerStage() != 0) {
            cutscene_.TickPartner(nowMs, localPed, net, studio);
            if (cutscene_.PartnerStage() >= 2 && cutscene_.PartnerStage() <= 7) {
                return;
            }
        }

        // 1. Clean World: zero ambient density + safe pruning of un-synced ambient entities
        if (cfg.cleanWorld) {
            iv::SetCarDensityMultiplier(0.0f);
            iv::SetRandomCarDensityMultiplier(0.0f);
            iv::SetParkedCarDensityMultiplier(0.0f);
            iv::SetPedDensityMultiplier(0.0f);
            iv::SetScenarioPedDensityMultiplier(0.0f, 0.0f);

            if (nowMs - lastCleanWorldMs_ >= 600) {
                lastCleanWorldMs_ = nowMs;
                AmbientWorldPruner::Hooks pruneHooks;
                pruneHooks.collectKeepPeds = [this](std::unordered_set<iv::Ped>& keep) {
                    for (const auto& kv : remoteSync_.Players()) {
                        if (kv.second.ped != 0) keep.insert(kv.second.ped);
                    }
                    for (const auto& kv : pedSync_.PartnerPeds()) {
                        if (kv.second.handle != 0) keep.insert(kv.second.handle);
                    }
                };
                pruneHooks.collectKeepVehicles = [this](std::unordered_set<iv::Vehicle>& keep) {
                    for (const auto& kv : vehicleSync_.PartnerVehicles()) {
                        if (kv.second.handle != 0) keep.insert(kv.second.handle);
                    }
                };
                ambientPruner_.Prune(localPed, pruneHooks, tmpPeds_, tmpVehs_);
            }
        }

        // 2. Smooth synced vehicle update + Partner-driven vehicle upstream sync
        vehicleSync_.UpdateSyncedVehiclesKinematics(nowMs, dt, localPed, net.GetLocalPlayerId(), false);
        vehicleSync_.MaybeSendPartnerDrivenVehicle(nowMs, localPed, net);

        // 3. Synced mission/combat peds + Partner combat damage detection
        pedSync_.UpdatePartnerSyncedPeds(nowMs, dt, localPed, net);

        // 4. Detect Partner damage dealt to synced vehicles
        vehicleSync_.CheckPartnerVehicleDamage(localPed, net);

        // 5. Prevent Partner from dying & breaking mission flow (GTA V-style instant co-op revive)
        combatHelper_.TickPartnerDeathGuard(nowMs, localPed);

        // 5b. Non-blocking Partner scripted mission object streaming/spawning
        {
            float plx = 0, ply = 0, plz = 0;
            iv::GetCharCoordinates(localPed, &plx, &ply, &plz);
            ScriptEnvSync::Instance().TickPartner(nowMs, plx, ply, plz, cutscene_.PartnerIn());
        }

        // 6. Partner cutscene standby is managed by OnCutsceneEvent (crash-safe)
    }

    ToastFn toastFn_;

    VehicleSyncHelper vehicleSync_;
    PedSyncHelper     pedSync_;

    // Host authoritative net-id counter (shared by vehicle & ped allocators)
    uint32_t nextNetId_ = 100;

    std::vector<iv::Vehicle> tmpVehs_;
    std::vector<iv::Ped>     tmpPeds_;

    WorldStatePayload lastWorldState_{};
    bool              hasWorldState_ = false;

    CutsceneSyncController cutscene_;
    FadeRegroupController  fadeRegroup_;
    RemotePlayerSync       remoteSync_;
    MissionBlipSync        missionBlips_;
    AmbientWorldPruner     ambientPruner_;

    ext::ExplosionSyncHelper explosionHelper_;
    ext::RadioSyncHelper     radioHelper_;
    policy::WantedSyncGuard  wantedGuard_;
    CombatCoopHelper         combatHelper_;

    worldtelem::Hooks MakeTelemetryHooks() {
        worldtelem::Hooks hooks;
        hooks.getNetIdForLocalVehicle = [this](iv::Vehicle veh, bool isHost) {
            return GetNetIdForLocalVehicle(veh, isHost);
        };
        hooks.syncedVehicleCount = [this](bool isHost) { return GetSyncedVehicleCount(isHost); };
        hooks.syncedPedCount     = [this](bool isHost) { return GetSyncedPedCount(isHost); };
        hooks.cutsceneActive     = [this]() { return IsCutsceneActive(); };
        return hooks;
    }

    void SendSyncTelemetry(iv::Ped localPed, NetClient& net) {
        worldtelem::SendSyncTelemetry(remoteSync_.Players(), net.IsHost(), localPed, net,
                                      MakeTelemetryHooks(), tmpPeds_, tmpVehs_);
    }

#ifdef GCIV_DEV_TELEMETRY
    void SendDeepTelemetry(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
        worldtelem::SendDeepTelemetry(
            remoteSync_.Players(), vehicleSync_.HostVehNetToHandle(), vehicleSync_.PartnerVehicles(),
            pedSync_.HostPedNetToHandle(), pedSync_.PartnerPeds(), missionBlips_.Blips(), deepCounters_,
            nowMs, localPed, net, MakeTelemetryHooks(), tmpPeds_, tmpVehs_);
    }
#endif

    telem::DeepCounters deepCounters_{};
    uint32_t lastPlayerSendMs_     = 0;
    uint32_t lastShotSentMs_       = 0;
    uint32_t lastWorldSendMs_      = 0;
    uint32_t lastVehSendMs_        = 0;
    uint32_t lastPedSendMs_        = 0;
    uint32_t lastCleanWorldMs_     = 0;
    uint32_t lastSyncTelemMs_      = 0;
    uint32_t lastDeepTelemMs_      = 0;
};

} // namespace gciv
