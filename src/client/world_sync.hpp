#pragma once

#include "char_studio.hpp"
#include "combat_coop_helper.hpp"
#include "mission_combat_objectives.hpp"
#include "mission_end_trace.hpp"
#include "config.hpp"
#include "cutscene_sync.hpp"
#include "deep_telemetry.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "ped_sync_helper.hpp"
#include "script_env_sync.hpp"
#include "vehicle_sync_helper.hpp"
#include "weapon_sync_helper.hpp"
#include "world_env_helpers.hpp"
#include "remote_player_sync.hpp"
#include "world_sync_ext.hpp"
#include "world_telemetry.hpp"
#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"
#include "../shared/vehicle_seat_policy.hpp"
#include "../shared/wanted_policy.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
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
        vhooks.isRemotePlayerPed = [this](iv::Ped p) {
            for (const auto& kv : remoteSync_.Players()) {
                if (kv.second.ped == p) return true;
            }
            return false;
        };
        vhooks.ejectSeatedPartnerPeds = [this](iv::Vehicle v) {
            pedSync_.EjectPedsFromVehicle(v);
        };
        vhooks.getHostVehNetId = [this]() -> uint32_t {
            const RemotePlayer* host = GetHostRemotePlayer();
            if (host && host->hasState && (host->state.flags & PF_IN_VEHICLE) != 0) {
                return host->state.vehNetId;
            }
            return 0u;
        };
        vhooks.findSafePassengerSeat = [this](iv::Vehicle v, uint32_t netId, int reqSeat) {
            return FindSafePassengerSeat(v, netId, reqSeat);
        };
        vhooks.getHostVehicleState = [this](bool& outInVeh, uint32_t& outVehNetId,
                                            int8_t& outSeatIndex, uint32_t& outLastStateMs) -> bool {
            const RemotePlayer* host = GetHostRemotePlayer();
            if (!host || !host->hasState) return false;
            outInVeh       = (host->state.flags & PF_IN_VEHICLE) != 0;
            outVehNetId    = host->state.vehNetId;
            outSeatIndex   = host->state.seatIndex;
            outLastStateMs = host->lastStateMs;
            return true;
        };
        vhooks.notifyToast = [this](const std::string& msg) { Notify(msg); };
        vhooks.deepCounters = &deepCounters_;
        vehicleSync_.Configure(std::move(vhooks));

        PedSyncHelper::Hooks phooks;
        phooks.allocNetId = [this]() { return nextNetId_++; };
        phooks.collectAnchors = [this](std::vector<policy::EntityPriorityRanker::PlayerAnchor>& out) {
            CollectPlayerAnchors(out);
        };
        phooks.collectRemotePeds = [this](std::unordered_set<iv::Ped>& keep) {
            remoteSync_.CollectReservedPeds(keep);
        };
        phooks.netIdForHostVehHandle = [this](iv::Vehicle veh) {
            return vehicleSync_.NetIdForHostHandle(veh);
        };
        phooks.vehicleByNetId = [this](uint32_t netId) {
            return vehicleSync_.GetLocalVehicleByNetId(netId, false);
        };
        phooks.getHostPed = [this]() -> iv::Ped {
            const RemotePlayer* host = GetHostRemotePlayer();
            return (host && host->ped != 0) ? host->ped : 0;
        };
        phooks.deepCounters = &deepCounters_;
        pedSync_.Configure(std::move(phooks));

        cutscene_.Configure(
            [this](iv::Vehicle veh) { return vehicleSync_.AllocateHostVehNetId(veh); },
            [this](float x, float y, float z, uint32_t vehNetId, int8_t seatIdx, uint32_t nowMs) {
                BeginFadeRegroup(x, y, z, vehNetId, seatIdx, nowMs);
            },
            [this](const std::string& msg) { Notify(msg); },
            [this]() {
                if (!fadeRegroup_.Active()) return;
                fadeRegroup_.SetActive(false);
                iv::DoScreenFadeIn(250);
                iv::SetPlayerControl(iv::GetPlayerId(), true);
            },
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
        rhooks.freePedPoolSlot = [this]() {
            iv::Ped me = iv::GetLocalPlayerPed();
            if (!iv::DoesCharExist(me)) return false;
            float lx = 0, ly = 0, lz = 0;
            iv::GetCharCoordinates(me, &lx, &ly, &lz);
            bool a = pedSync_.EvictLowestPriorityPartnerPed(lx, ly, lz);
            bool b = pedSync_.EvictLowestPriorityPartnerPed(lx, ly, lz);
            return a || b;
        };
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

    void SaveReloadRideHandoff(bool isHotReload, bool isHost) {
        if (!isHotReload) {
            SetEnvironmentVariableA("GCIV_HOTRELOAD_RIDE", nullptr);
            return;
        }
        iv::Ped me = iv::GetLocalPlayerPed();
        iv::Vehicle localVeh = 0;
        uint32_t oldNetId = 0, modelHash = 0;
        int seatIdx = -2;
        int ridingWithHost = 0;
        if (iv::DoesCharExist(me) && iv::IsCharInAnyCar(me)) {
            iv::StoreCarCharIsInNoSave(me, &localVeh);
            if (iv::DoesVehicleExist(localVeh)) {
                iv::GetCarModel(localVeh, &modelHash);
                oldNetId = isHost ? vehicleSync_.NetIdForHostHandle(localVeh)
                                  : GetNetIdForLocalVehicle(localVeh, false);
                iv::Ped drv = 0;
                iv::GetDriverOfCar(localVeh, &drv);
                if (drv == me) {
                    seatIdx = -1;
                } else {
                    uint32_t maxP = 0;
                    iv::GetMaximumNumberOfPassengers(localVeh, &maxP);
                    if (maxP > 8u) maxP = 8u;
                    for (uint32_t s = 0; s < maxP; ++s) {
                        iv::Ped occ = 0;
                        iv::GetCharInCarPassengerSeat(localVeh, s, &occ);
                        if (occ == me) { seatIdx = static_cast<int>(s); break; }
                    }
                    if (seatIdx < 0) seatIdx = 0;
                }
                if (!isHost && oldNetId != 0) {
                    const RemotePlayer* host = GetHostRemotePlayer();
                    if (host && host->hasState &&
                        (host->state.flags & PF_IN_VEHICLE) != 0 &&
                        host->state.vehNetId == oldNetId) {
                        ridingWithHost = 1;
                    }
                }
                // Gently halt a passenger car during the ~1s hot-reload gap (never FreezeCarPosition)
                if (!isHost && seatIdx >= 0) {
                    iv::SetCarForwardSpeed(localVeh, 0.0f);
                }
            }
        }
        char buf[128]{};
        std::snprintf(buf, sizeof(buf), "%u %d %u %u %d %d %d %d %u",
                      static_cast<unsigned>(GetTickCount()),
                      static_cast<int>(localVeh),
                      static_cast<unsigned>(oldNetId),
                      static_cast<unsigned>(modelHash),
                      seatIdx, ridingWithHost, 1, isHost ? 1 : 0,
                      static_cast<unsigned>(isHost ? nextNetId_ : 0u));
        SetEnvironmentVariableA("GCIV_HOTRELOAD_RIDE", buf);
    }

    void LoadReloadRideHandoff(const ClientConfig& cfg) {
        reloadRide_ = ReloadRideHandoff{};
        char buf[128]{};
        DWORD n = GetEnvironmentVariableA("GCIV_HOTRELOAD_RIDE", buf, static_cast<DWORD>(sizeof(buf)));
        SetEnvironmentVariableA("GCIV_HOTRELOAD_RIDE", nullptr);
        if (n == 0 || n >= sizeof(buf)) return;

        unsigned savedTick = 0, oldNet = 0, model = 0, savedNextNet = 0;
        int vehH = 0, seat = -2, withHost = 0, fromHot = 0, wasH = 0;
        // The allocator watermark is optional when the previous payload predates it.
        if (std::sscanf(buf, "%u %d %u %u %d %d %d %d %u",
                        &savedTick, &vehH, &oldNet, &model, &seat, &withHost, &fromHot, &wasH,
                        &savedNextNet) < 8) {
            return;
        }
        uint32_t now = GetTickCount();
        if (static_cast<int32_t>(now - savedTick) < 0 || (now - savedTick) > 15000u) return;

        if (fromHot != 0 && wasH != 0) {
            nextNetId_ = policy::HotReloadRidePolicy::NextHostNetIdAfterReload(nextNetId_, savedNextNet, oldNet);
        }

        if (fromHot && !wasH && cfg.cleanWorld && !IVHooks::Instance().IsLoadscreenShown()) {
            iv::SetCarDensityMultiplier(0.0f);
            iv::SetRandomCarDensityMultiplier(0.0f);
            iv::SetParkedCarDensityMultiplier(0.0f);
            iv::SetPedDensityMultiplier(0.0f);
            iv::SetScenarioPedDensityMultiplier(0.0f, 0.0f);
        }

        if (vehH != 0 && iv::DoesVehicleExist(static_cast<iv::Vehicle>(vehH))) {
            reloadRide_.active            = true;
            reloadRide_.fromHotReload     = (fromHot != 0);
            reloadRide_.wasHost           = (wasH != 0);
            reloadRide_.wasRidingWithHost = (withHost != 0);
            reloadRide_.handle            = static_cast<iv::Vehicle>(vehH);
            reloadRide_.oldVehNetId       = oldNet;
            reloadRide_.modelHash         = model;
            reloadRide_.seatIndex         = static_cast<int8_t>(seat);
            reloadRide_.savedTickMs       = savedTick;
            reloadRide_.initMs            = now;
            if (!reloadRide_.wasHost) {
                iv::SetCarAsMissionCar(reloadRide_.handle);
            }
            GCIV_LOG("WorldSync: Restored ride handoff across hot-reload (veh=%d net=%u seat=%d withHost=%d)",
                     reloadRide_.handle, reloadRide_.oldVehNetId, static_cast<int>(reloadRide_.seatIndex),
                     reloadRide_.wasRidingWithHost ? 1 : 0);
        }
    }

    void ReplayWeaponsToPartner(NetClient& net, uint32_t targetPlayerId) {
        iv::Ped me = iv::GetLocalPlayerPed();
        weaponSync_.ReplayHostWeaponsToPartner(me, net, targetPlayerId);
    }

    enum class ResetReason { Disconnect, Unload, HotReload };

    void ResetAll(ResetReason reason = ResetReason::Disconnect) {
        const bool isHotReload = reason == ResetReason::HotReload;
        remoteSync_.Cleanup();
        MissionVehicleSeats::Instance().Clear();
        MissionCombatObjectives::Instance().Reset();
        // STEP 1 (FIRST): delete synced peds via SafeDeletePed so seated NPCs vacate cars
        // before synced vehicles are deleted!
        pedSync_.ResetAll();
        // STEP 2: delete synced vehicles (never deleting the car the local player is sitting in)
        vehicleSync_.ResetAll(isHotReload);
        missionBlips_.Cleanup();

        if (reason == ResetReason::Disconnect) {
            cutscene_.OnDisconnected();
        } else {
            cutscene_.Reset();
        }
        if (!cutscene_.IsCutsceneActive() && (fadeRegroup_.Active() || !iv::IsScreenFadedIn())) {
            iv::DoScreenFadeIn(250);
            iv::SetPlayerControl(iv::GetPlayerId(), true);
        }
        fadeRegroup_.SetActive(false);
        if (!isHotReload) {
            iv::SetCarDensityMultiplier(1.0f);
            iv::SetRandomCarDensityMultiplier(1.0f);
            iv::SetParkedCarDensityMultiplier(1.0f);
            iv::SetPedDensityMultiplier(1.0f);
            iv::SetScenarioPedDensityMultiplier(1.0f, 1.0f);
        }
        hasWorldState_ = false;
        hasLastHostPos_ = false;
        lastAutoRegroupMs_ = 0;
        iv::ReleaseWeather();
        iv::ReleaseTimeOfDay();
        explosionHelper_.Reset();
        radioHelper_.Reset();
        wantedGuard_.Clear();
        worldStampHost_ = 0;
        wantedPolicy_ = {};
        combatHelper_.Reset();
        weaponSync_.Reset();
        hostPlayerId_ = 0;
        localIsHost_  = false;
        knownNames_.clear();
        ScriptEnvSync::Instance().ResetSession(cutscene_.PartnerIn());
    }

    void OnWelcome(uint32_t hostPlayerId, uint32_t localId, uint16_t features) {
        hostPlayerId_ = hostPlayerId;
        localIsHost_  = (localId != 0u && hostPlayerId == localId);
        remoteSync_.SetHostPlayerId(hostPlayerId_);
        remoteSync_.Damage().SetFeatures(features);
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
                knownNames_.erase(it->first);
                it = remoteSync_.Players().erase(it);
            } else {
                ++it;
            }
        }
        knownNames_[p.playerId] = newName;
        auto& rp = remoteSync_.Players()[p.playerId];
        rp.playerId = p.playerId;
        rp.username = newName;
        rp.isHost   = policy::RemoteRosterPolicy::ResolveIsHost(p.playerId, hostPlayerId_, p.isHost != 0);
        rp.episode  = p.episode;
        Notify(rp.username + " joined the co-op session.");
        GCIV_LOG("WorldSync: PlayerJoin id=%u name='%s' host=%d", rp.playerId, rp.username.c_str(), rp.isHost ? 1 : 0);
    }

    void OnPlayerLeave(uint32_t playerId) {
        knownNames_.erase(playerId);
        if (hostPlayerId_ == playerId) {
            hostPlayerId_ = 0;
            remoteSync_.SetHostPlayerId(0);
        }
        auto it = remoteSync_.Players().find(playerId);
        if (it == remoteSync_.Players().end()) return;
        std::string name = it->second.username;
        remoteSync_.DestroyVisuals(it->second);
        remoteSync_.Players().erase(it);
        Notify(name + " left the session.");
    }

    void OnRoleUpdate(uint32_t newHostId, uint32_t localId, uint32_t seq, uint32_t nowMs) {
        const bool wasHost = localIsHost_;
        if (newHostId != hostPlayerId_) {
            cutscene_.OnHostChanged(seq);
            worldStampHost_ = 0;
            wantedPolicy_ = {};
            MissionVehicleSeats::Instance().Clear();
            MissionCombatObjectives::Instance().Reset();
        }
        hostPlayerId_ = newHostId;
        if (localId != 0u) localIsHost_ = (newHostId == localId);
        remoteSync_.SetHostPlayerId(newHostId);
        if (wasHost && !localIsHost_) combatHelper_.ClearReinforcements();
        if (wasHost != localIsHost_) PreserveRoleHandoffRide(nowMs);
        // Clear old partner-side caches if becoming Host
        if (newHostId != 0) {
            missionBlips_.Cleanup();
        }
        weaponSync_.Reset();
    }

    // --- Incoming Gameplay Packets ---
    void OnPlayerState(const PlayerStatePayload& ps, uint32_t localId, uint32_t nowMs,
                       uint32_t hostPlayerId, uint32_t seq) {
        if (ps.playerId == 0 || ps.playerId == localId) return;
        if (hostPlayerId != 0u && hostPlayerId != hostPlayerId_) {
            hostPlayerId_ = hostPlayerId;
            localIsHost_  = (localId != 0u && hostPlayerId == localId);
            remoteSync_.SetHostPlayerId(hostPlayerId_);
        }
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
        if (!rp.stateSequence.Accept(seq)) return;
        if (rp.playerId == 0) {
            rp.playerId = sp.playerId;
            auto nit = knownNames_.find(sp.playerId);
            rp.username = (nit != knownNames_.end() && !nit->second.empty())
                              ? nit->second
                              : ("Player " + std::to_string(sp.playerId));
        }
        rp.isHost      = policy::RemoteRosterPolicy::ResolveIsHost(sp.playerId, hostPlayerId_, rp.isHost);
        if (rp.hasState && policy::RemoteAnimPolicy::ShouldResetPlayerPose(
                rp.state, sp, rp.poses.teleportSnapDist)) {
            rp.poses.Clear();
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

    void OnWantedRise(const CoopCmdPayload& cmd, uint32_t nowMs) {
        if (cutscene_.IsCutsceneActive() || wantedGuard_.IsInSuppressWindow(nowMs)) return;
        const auto pid = iv::GetPlayerId();
        uint32_t current = 0;
        iv::StoreWantedLevel(pid, &current);
        if (!policy::WantedPolicy::AcceptRise(nowMs, cmd.netId, current, cmd.reserved, cmd.flag)) return;
        iv::AlterWantedLevelNoDrop(pid, cmd.flag);
        iv::ApplyWantedLevelChangeNow(pid);
    }

    void OnWorldState(const WorldStatePayload& ws, NetClient& net, uint32_t nowMs) {
        if (net.IsHost() || !net.GetHostPlayerId()) return;
        if (worldStampHost_ != net.GetHostPlayerId()) {
            worldStampHost_ = net.GetHostPlayerId();
            worldStamp_ = {};
            wantedPolicy_ = {};
        }
        if (!worldStamp_.Accept(ws.timestampMs)) return;
        lastWorldState_ = ws;
        hasWorldState_  = true;
        if (cutscene_.IsCutsceneActive()) {
            wantedPolicy_ = {};
            const bool playing = cutscene_.IsPartnerPlaybackActive();
            if (playing) {
                uint32_t current = 0;
                iv::GetCurrentWeather(&current);
                if (policy::CutsceneStagePolicy::SyncPlaybackWeather(
                        playing, cutscene_.IsPartnerWaitingToSkipCutscene(), current, ws.weather))
                    iv::ForceWeatherNow(ws.weather);
            }
            return;
        }

        // Apply weather immediately
        iv::ForceWeatherNow(ws.weather);

        // Apply time of day if drifted by more than 1 minute
        uint32_t curH = 0, curM = 0;
        iv::GetTimeOfDay(&curH, &curM);
        if (curH != ws.hour || std::abs(static_cast<int>(curM) - static_cast<int>(ws.minute)) > 1) {
            iv::SetTimeOfDay(ws.hour, ws.minute);
        }

        // Apply wanted level when the local clear-wanted grace period permits it.
        iv::Player pid = iv::GetPlayerId();
        uint32_t curWanted = 0;
        iv::StoreWantedLevel(pid, &curWanted);
        using Action = policy::WantedPolicy::Action;
        const auto action = wantedPolicy_.Observe(ws.timestampMs, ws.wantedLevel, curWanted,
                                                  wantedGuard_.IsInSuppressWindow(nowMs));
        if (action == Action::RequestRise && net.GetHostPlayerId() != 0) {
            CoopCmdPayload cmd{};
            cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
            cmd.targetPlayerId = net.GetHostPlayerId();
            cmd.netId = ws.timestampMs; // Echo the host clock, never compare client clocks.
            cmd.reserved = ws.wantedLevel;
            cmd.flag = static_cast<uint8_t>(curWanted);
            std::memcpy(cmd.text, "@SYS:WANT", sizeof("@SYS:WANT"));
            net.SendReliable(MsgType::CoopCmd, cmd);
        } else if (action == Action::Clear) {
            iv::ClearWantedLevel(pid);
        } else if (action == Action::Match) {
            iv::AlterWantedLevel(pid, ws.wantedLevel);
            iv::ApplyWantedLevelChangeNow(pid);
        }

        // Sync mission blips cleanly
        missionBlips_.Sync(ws);
    }

    void OnVehicleBatch(const VehicleBatchPayload& batch, uint32_t senderId, uint32_t localId, bool isHost, uint32_t nowMs) {
        vehicleSync_.OnVehicleBatch(batch, senderId, localId, hostPlayerId_, isHost, nowMs, cutscene_.PartnerIn());
    }

    void OnPedBatch(const PedBatchPayload& batch, uint32_t source, uint32_t sequence, uint32_t nowMs) {
        pedSync_.OnPedBatch(batch, source, sequence, nowMs, cutscene_.PartnerIn());
    }

    void OnBulletShot(const BulletShotPayload& bs, uint32_t localId) {
        if (bs.shooterPlayerId == localId) return;
        if (!policy::WireSanitizer::IsValidWorldPos(bs.fromX, bs.fromY, bs.fromZ) ||
            !policy::WireSanitizer::IsValidWorldPos(bs.toX, bs.toY, bs.toZ)) {
            GCIV_LOG("WorldSync: Dropped BulletShot with invalid coords");
            return;
        }
        auto it = remoteSync_.Players().find(bs.shooterPlayerId);
        if (it != remoteSync_.Players().end()) {
            RemotePlayer& rp = it->second;
            uint32_t now = GetTickCount();
            rp.lastBulletShotMs = (now != 0u) ? now : 1u;
            rp.state.aimX = bs.toX;
            rp.state.aimY = bs.toY;
            rp.state.aimZ = bs.toZ;
        }
    }

    // Peds of the other human players (their avatars / replicas): never mission companions.
    void CollectRemotePlayerPeds(std::vector<iv::Ped>& out) {
        for (const auto& kv : remoteSync_.Players())
            if (kv.second.ped != 0) out.push_back(kv.second.ped);
    }

    void OnEntityDamage(const EntityDamagePayload& dmg, bool isHost) {
#if defined(GCIV_DEV_TELEMETRY)
        if (isHost && !dmg.isVehicle)
            GCIV_LOG("Combat: Host received partner %u hit net=%u damage=%d", dmg.attackerPlayerId,
                     dmg.targetNetId, static_cast<int>(dmg.damage));
#endif
        if (cutscene_.AnyActive() || !dmg.targetNetId || dmg.damage <= 0) {
            LogDroppedHit(dmg, policy::PedCombatPolicy::HostHitText(policy::PedCombatPolicy::HostHit::Ignore));
            return;
        }
        if (!isHost && (!dmg.isVehicle || dmg.damage > 1000)) return;
        if (dmg.isVehicle) {
            iv::Vehicle v = GetLocalVehicleByNetId(dmg.targetNetId, isHost);
            if (iv::DoesVehicleExist(v) && !iv::IsCarDead(v)) {
                if (!isHost) {
                    const auto me = iv::GetLocalPlayerPed();
                    iv::Ped driver = 0;
                    iv::GetDriverOfCar(v, &driver);
                    if (!iv::DoesCharExist(me) || driver != me || iv::IsCharDead(me)) return;
                }
                if (isHost && iv::GetMissionFlag() && iv::IsCarAMissionCar(v)) {
                    MissionCombatObjectives::Instance().RecordVehicleHit(v, GetTickCount());
                }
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
            using CP = policy::PedCombatPolicy;
            auto it = pedSync_.HostPedNetToHandle().find(dmg.targetNetId);
            const bool mapped = it != pedSync_.HostPedNetToHandle().end();
            const iv::Ped p = mapped ? it->second : 0;
            const bool exists = mapped && iv::DoesCharExist(p);
            const auto verdict = CP::ClassifyHostHit(false, dmg.damage, mapped, exists,
                                                     exists && iv::IsCharDead(p));
            if (verdict != CP::HostHit::Apply) {
                LogDroppedHit(dmg, CP::HostHitText(verdict));
                return;
            }
            uint32_t hp = 0;
            iv::GetCharHealth(p, &hp);
            const uint32_t hitPoints = CP::DamageOnHost(dmg, hp);
            iv::DamageChar(p, hitPoints, false);
#if defined(GCIV_DEV_TELEMETRY)
            uint32_t after = 0;
            iv::GetCharHealth(p, &after);
            GCIV_LOG("Combat: partner %u hit original net=%u hp=%u->%u damage=%u lethal=%u",
                     dmg.attackerPlayerId, dmg.targetNetId, hp, after, hitPoints,
                     static_cast<unsigned>(dmg.isHeadshot));
#endif
        }
    }

    static void LogDroppedHit(const EntityDamagePayload& dmg, const char* why) {
#if defined(GCIV_DEV_TELEMETRY)
        GCIV_LOG("Combat: partner %u hit on net=%u DROPPED on Host: %s (damage=%d)",
                 dmg.attackerPlayerId, dmg.targetNetId, why, static_cast<int>(dmg.damage));
#else
        (void)dmg; (void)why;
#endif
    }

    void OnPlayerHit(const PlayerHitPayload& hit, uint32_t senderId, uint32_t nowMs) {
        if (cutscene_.AnyActive() || fadeRegroup_.Active() || !iv::IsScreenFadedIn()) return;
        const iv::Ped ped = iv::GetLocalPlayerPed();
        if (iv::DoesCharExist(ped)) remoteSync_.Damage().ApplyHit(hit, senderId, ped, nowMs);
    }

    void SuspendPlayerDamage(uint32_t nowMs) {
        remoteSync_.Damage().ObserveLocal(0, false, nowMs);
        PlayerDamageFilter::Instance().Clear();
    }

    void OnCutsceneEvent(const CutsceneEventPayload& ce, const ClientConfig& cfg,
                         CharStudio& studio, uint32_t nowMs, uint32_t seq) {
        // The server sends this only to Partners. It may arrive before the RoleUpdate.
        cutscene_.OnEvent(ce, cfg, studio, nowMs, seq);
    }

    void OnCutscenePreload(const CoopCmdPayload& cmd, const ClientConfig& cfg,
                           CharStudio& studio, uint32_t nowMs, uint32_t seq) {
        cutscene_.OnPreload(cmd, cfg, studio, nowMs, seq);
    }

    // Smooth fade regroup (with hard 2.5s timeout so screen NEVER stays faded out)
    void BeginFadeRegroup(float x, float y, float z, uint32_t vehNetId, int8_t seatIdx, uint32_t nowMs) {
        if (!localIsHost_ && cutscene_.IsCutsceneActive()) {
            cutscene_.ScheduleRegroup(x, y, z, vehNetId, seatIdx);
            return;
        }
        fadeRegroup_.Begin(x, y, z, vehNetId, seatIdx, nowMs);
    }

    // Fade, then move the local player's vehicle (and everyone in it) to x,y,z.
    void BeginVehicleWarp(float x, float y, float z, float heading, uint32_t nowMs) {
        fadeRegroup_.BeginVehicle(x, y, z, heading, nowMs);
    }

    // --- Main Per-Tick Update ---
    void Tick(uint32_t nowMs, float dt, NetClient& net, CharStudio& studio, const ClientConfig& cfg) {
        remoteSync_.RecoverProtagonist();
        const bool connected = net.IsConnected();
        if (!connected && !cutscene_.PartnerIn()) return;

        iv::Ped localPed = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(localPed)) return;
        if (!connected) {
            IVHooks::Instance().SetTickPhase("world.P_Cutscene");
            cutscene_.TickPartner(nowMs, localPed, net, studio);
            return;
        }

        const bool isHost = net.IsHost();
        localIsHost_ = isHost;
        if (isHost && reloadRide_.active && reloadRide_.wasHost) RestoreReloadedHostRide(nowMs, localPed);
        if (net.GetHostPlayerId() != 0u && net.GetHostPlayerId() != hostPlayerId_) {
            hostPlayerId_ = net.GetHostPlayerId();
            remoteSync_.SetHostPlayerId(hostPlayerId_);
        }

        fadeRegroup_.TickSettle(nowMs);
        // 1. Let the native cinematic control the screen and ped until it finishes.
        if (fadeRegroup_.Active() && !cutscene_.IsCutsceneActive()) {
            fadeRegroup_.Tick(nowMs, localPed,
                [this, isHost](uint32_t netId) { return GetLocalVehicleByNetId(netId, isHost); },
                [this](iv::Vehicle v, uint32_t netId, int reqSeat) {
                    return FindSafePassengerSeat(v, netId, reqSeat);
                });
        }
        telem::TickFrameStats(deepCounters_, nowMs, localPed, net);
        remoteSync_.Damage().ObserveLocal(localPed, !iv::IsCharDead(localPed), nowMs);

        // 2. Latch single-frame local gunshots every tick so 20 Hz PlayerState never misses semi-auto fire
        if (iv::IsCharShooting(localPed)) {
            lastLocalShotMs_ = (nowMs != 0u) ? nowMs : 1u;
            if (nowMs - lastShotSentMs_ >= 80u) {
                lastShotSentMs_ = nowMs;
                SendLocalBulletShot(localPed, net);
            }
        }

        // 3. Broadcast local player state at 20 Hz
        if (nowMs - lastPlayerSendMs_ >= 50) {
            lastPlayerSendMs_ = nowMs;
            SendLocalPlayerState(nowMs, localPed, net, isHost);
        }

        const bool hadPartnerCutscene = cutscene_.PartnerIn();
        if (!isHost) ScriptEnvSync::Instance().SetCaptureEnabled(false);
        if ((!isHost || hadPartnerCutscene) && cutscene_.HasPartnerWork()) {
            IVHooks::Instance().SetTickPhase("world.P_Cutscene");
            cutscene_.TickPartner(nowMs, localPed, net, studio);
            // The stage can replace the protagonist ped. Read its new handle for telemetry.
            localPed = iv::GetLocalPlayerPed();
            if (!iv::DoesCharExist(localPed)) return;
        }

        // 4. Pause entity changes while the Partner's native cutscene owns the local world.
        const bool pauseWorldSync = hadPartnerCutscene || (!isHost &&
            policy::LocalGameplaySafetyPolicy::ShouldPausePartnerWorldSync(
                IsCutsceneActive(), iv::IsScreenFadedIn(), fadeRegroup_.Active()));
        if (!pauseWorldSync) {
            IVHooks::Instance().SetTickPhase("world.Rem");
            if (!isHost) YieldLocalMissionSeat(localPed, nowMs);
            remoteSync_.Update(nowMs, dt, localPed, studio, net, isHost, cfg.remoteProtagonist);

            // 5. Explosion relay + shared vehicle radio sync (Host and Partner)
            IVHooks::Instance().SetTickPhase("world.Ext");
            explosionHelper_.TickLocalExplosions(nowMs, localPed, net);
            radioHelper_.TickSharedRadioSync(nowMs, localPed, net,
                [this, isHost](iv::Vehicle veh) { return GetNetIdForLocalVehicle(veh, isHost); });

            // 6. Role-specific world sync
            IVHooks::Instance().SetTickPhase("world.Role");
            if (isHost) {
                TickHost(nowMs, dt, localPed, net);
            } else {
                TickPartner(nowMs, dt, localPed, net, studio, cfg);
            }
        }
        IVHooks::Instance().SetTickPhase("world.Telem");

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

    void YieldRemoteMissionSeats(iv::Vehicle vehicle, uint16_t claims) {
        for (auto& entry : remoteSync_.Players()) {
            const auto ped = entry.second.ped;
            if (!iv::DoesCharExist(ped) || !iv::IsCharInCar(ped, vehicle)) continue;
            const int seat = MissionVehicleSeats::SeatOf(vehicle, ped);
            if (policy::MissionSeatPolicy::IsClaimed(claims, seat)) {
                MissionVehicleSeats::YieldSeat(ped, vehicle, claims);
            }
        }
    }

    // --- Accessors for PartnerRide & HudMenu ---
    iv::Vehicle GetLocalVehicleByNetId(uint32_t netId, bool isHost) const {
        return vehicleSync_.GetLocalVehicleByNetId(netId, isHost);
    }

    uint32_t GetNetIdForLocalVehicle(iv::Vehicle veh, bool isHost) const {
        return vehicleSync_.GetNetIdForLocalVehicle(veh, isHost);
    }

    uint16_t MissionSeatClaims(iv::Vehicle vehicle, uint32_t netId, uint32_t nowMs) const {
        if (localIsHost_) return MissionVehicleSeats::Instance().Claims(vehicle, nowMs);

        uint16_t claims = MissionVehicleSeats::Instance().ReceivedClaims(netId, nowMs);
        const auto* host = GetHostRemotePlayer();
        if (host && host->hasState && host->state.vehNetId == netId &&
            (host->state.flags & PF_IN_VEHICLE) != 0 &&
            nowMs - host->lastStateMs <= policy::DriverSeatArbitrationPolicy::kHostStateFreshMs) {
            claims |= policy::MissionSeatPolicy::SeatBit(host->state.seatIndex);
        }
        for (const auto& entry : pedSync_.PartnerPeds()) {
            const auto& ped = entry.second;
            claims |= policy::VehicleSeatPolicy::SyncedPedClaim(
                ped.data, netId, ped.lastRecvMs, nowMs, [&](int seat) {
                    if (!ped.handle || !iv::DoesCharExist(ped.handle) || iv::IsCharDead(ped.handle))
                        return false;
                    uint32_t count = 0;
                    iv::GetMaximumNumberOfPassengers(vehicle, &count);
                    return static_cast<uint32_t>(seat) < count &&
                           MissionVehicleSeats::Occupant(vehicle, seat) == ped.handle;
                });
        }
        return claims;
    }

    void YieldLocalMissionSeat(iv::Ped localPed, uint32_t nowMs) {
        if (!iv::IsCharInAnyCar(localPed)) return;
        iv::Vehicle vehicle = 0;
        iv::StoreCarCharIsInNoSave(localPed, &vehicle);
        const uint32_t netId = GetNetIdForLocalVehicle(vehicle, false);
        if (netId == 0 || !iv::DoesVehicleExist(vehicle)) return;
        const uint16_t claims = MissionSeatClaims(vehicle, netId, nowMs);
        const int seat = MissionVehicleSeats::SeatOf(vehicle, localPed);
        if (policy::MissionSeatPolicy::IsClaimed(claims, seat)) {
            MissionVehicleSeats::YieldSeat(localPed, vehicle, claims);
            GCIV_LOG("Mission seat: Partner yielded seat %d in vehicle %u", seat, netId);
        }
    }

    // Pick a free passenger seat that NEVER displaces a mission character or synced ped.
    // During missions on 4-seat vehicles, prefers rear-right (2) then rear-left (1) first
    // so story NPCs (Roman, Michelle, Brucie, Little Jacob) keep the front seat (0).
    int FindSafePassengerSeat(iv::Vehicle veh, uint32_t vehNetId, int requestedSeat = -1) const {
        if (!iv::DoesVehicleExist(veh)) return -1;
        uint32_t maxP = 0;
        iv::GetMaximumNumberOfPassengers(veh, &maxP);
        uint32_t limit = std::min<uint32_t>(maxP, 8u);
        if (limit == 0) return -1;
        const uint32_t nowMs = GetTickCount();
        const uint16_t claims = MissionSeatClaims(veh, vehNetId, nowMs);
        uint32_t openMask = 0u;
        for (uint32_t s = 0u; s < limit; ++s) {
            if (!iv::IsCarPassengerSeatFree(veh, s)) continue;
            iv::Ped occ = 0;
            iv::GetCharInCarPassengerSeat(veh, s, &occ);
            if (iv::DoesCharExist(occ)) continue;
            if (policy::MissionSeatPolicy::IsClaimed(claims, static_cast<int>(s))) continue;
            openMask |= (1u << s);
        }
        const bool inMission = (hasWorldState_ && lastWorldState_.inMission != 0);
        const bool frontReserved = policy::MissionSeatPolicy::IsClaimed(claims, 0);
        return policy::PassengerEntryPolicy::ChooseSafePassengerSeat(
            limit, openMask, inMission, frontReserved, requestedSeat);
    }

    bool FindNearestTeammateDrivenVehicle(float lx, float ly, float lz, float maxDistM,
                                          bool isHost, iv::Vehicle& outVeh,
                                          uint32_t& outNetId, float& outDist) const {
        outVeh = 0;
        outNetId = 0;
        outDist = maxDistM + 1.0f;
        bool found = false;
        for (const auto& kv : remoteSync_.Players()) {
            const RemotePlayer& rp = kv.second;
            if (!rp.hasState || (rp.state.flags & PF_IN_VEHICLE) == 0 || rp.state.vehNetId == 0) continue;
            iv::Vehicle v = GetLocalVehicleByNetId(rp.state.vehNetId, isHost);
            if (!iv::DoesVehicleExist(v) || iv::IsCarDead(v)) continue;
            bool isDriver = (rp.state.seatIndex < 0);
            if (!isDriver && iv::DoesCharExist(rp.ped)) {
                iv::Ped drv = 0;
                iv::GetDriverOfCar(v, &drv);
                if (drv == rp.ped) isDriver = true;
            }
            if (!isDriver) continue;
            float vx = 0, vy = 0, vz = 0;
            iv::GetCarCoordinates(v, &vx, &vy, &vz);
            float d = Math::Dist3D(lx, ly, lz, vx, vy, vz);
            if (d <= maxDistM && d < outDist) {
                outVeh   = v;
                outNetId = rp.state.vehNetId;
                outDist  = d;
                found    = true;
            }
        }
        return found;
    }

    // Register a Host-spawned Wingman vehicle so it gets prioritized in VehicleBatch
    uint32_t RegisterHostWingmanVehicle(iv::Vehicle veh, uint32_t ownerPlayerId) {
        return vehicleSync_.RegisterWingmanVehicle(veh, ownerPlayerId);
    }

    const RemotePlayer* GetHostRemotePlayer() const {
        return remoteSync_.GetHost(localIsHost_);
    }

    const std::unordered_map<uint32_t, RemotePlayer>& GetRemotePlayers() const { return remoteSync_.Players(); }
    bool IsSyncedPedReplica(iv::Ped ped) const { return pedSync_.IsReplica(ped); }
    uint32_t SyncedPedLastCombatMs(iv::Ped ped) const { return pedSync_.ReplicaLastCombatMs(ped); }
    WeaponSyncHelper& Weapons() { return weaponSync_; }
    const WorldStatePayload& GetLastWorldState() const { return lastWorldState_; }
    bool HasWorldState() const { return hasWorldState_; }

    // True while any story cutscene is running (host-driven, partner-driven,
    // or a local cutscene that has loaded but not finished). The HUD uses this
    // to hide co-op elements over cutscenes.
    bool IsCutsceneActive() const {
        return cutscene_.IsCutsceneActive();
    }

    bool IsRegrouping() const { return fadeRegroup_.Active(); }
    bool IsPartnerPlaybackActive() const {
        return cutscene_.IsPartnerPlaybackActive();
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
        if (weaponSync_.OnPartnerSysCmd(sysPayload)) return;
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
                const auto sender = remoteSync_.Players().find(senderId);
                const auto ped = sender != remoteSync_.Players().end() ? sender->second.ped : 0;
                explosionHelper_.ApplyRemoteExplosion(ped, cmd.x, cmd.y, cmd.z,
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
    void PreserveRoleHandoffRide(uint32_t nowMs) {
        const iv::Ped localPed = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(localPed) || !iv::IsCharInAnyCar(localPed)) return;
        iv::Vehicle ride = 0;
        iv::StoreCarCharIsInNoSave(localPed, &ride);
        if (!iv::DoesVehicleExist(ride)) return;
        if (localIsHost_) {
            const uint32_t retainedId = vehicleSync_.RetainPromotedHostRide(ride);
            nextNetId_ = policy::HotReloadRidePolicy::NextHostNetIdAfterReload(nextNetId_, 0, retainedId);
            return;
        }

        const RemotePlayer* host = GetHostRemotePlayer();
        if (host && host->hasState && (host->state.flags & PF_IN_VEHICLE) != 0) {
            vehicleSync_.RetainDemotedHostRide(ride, host->state.vehNetId, host->lastStateMs, nowMs);
        }
    }

    void RestoreReloadedHostRide(uint32_t nowMs, iv::Ped localPed) {
        reloadRide_.active = false;
        if (!reloadRide_.fromHotReload || nowMs - reloadRide_.savedTickMs > 15000u) return;

        const iv::Vehicle ride = reloadRide_.handle;
        const bool stillOccupied = iv::DoesVehicleExist(ride) && iv::IsCharInCar(localPed, ride);
        uint32_t currentModel = 0;
        if (stillOccupied) iv::GetCarModel(ride, &currentModel);
        if (!policy::HotReloadRidePolicy::CanRestoreHostRide(reloadRide_.wasHost, localIsHost_,
                stillOccupied, reloadRide_.modelHash, currentModel)) return;

        if (vehicleSync_.RestoreHostVehNetId(ride, reloadRide_.oldVehNetId)) {
            GCIV_LOG("WorldSync: Restored Host ride handle=%d with netId=%u across hot-reload",
                     ride, reloadRide_.oldVehNetId);
        }
    }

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

    void SendLocalPlayerState(uint32_t nowMs, iv::Ped localPed, NetClient& net, bool isHost) {
        PlayerStatePayload ps{};
        ps.playerId    = net.GetLocalPlayerId();
        ps.timestampMs = nowMs;

        iv::GetCharModel(localPed, &ps.modelHash);
        iv::GetCurrentCharWeapon(localPed, &ps.weaponHash);
        iv::GetCharCoordinates(localPed, &ps.posX, &ps.posY, &ps.posZ);
        iv::GetCharVelocity(localPed, &ps.velX, &ps.velY, &ps.velZ);
        iv::GetCharHeading(localPed, &ps.heading);
        ext::ComputeAimTarget(localPed, ps.aimX, ps.aimY, ps.aimZ);

        uint32_t hp = 200, arm = 0;
        iv::GetCharHealth(localPed, &hp);
        iv::GetCharArmour(localPed, &arm);
        ps.health  = static_cast<int16_t>(std::min<uint32_t>(hp, 30000));
        ps.armor   = static_cast<int16_t>(std::min<uint32_t>(arm, 30000));
        ps.episode = static_cast<uint8_t>(IVHooks::Instance().GetCurrentEpisodeMemory());

        const bool inVeh = iv::IsCharInAnyCar(localPed);
        const bool localShotNow = iv::IsCharShooting(localPed) ||
            policy::AimShootAnimPolicy::IsShotLatched(lastLocalShotMs_, nowMs);

        uint32_t flags = PF_EXPLICIT_ANIM;
        if (iv::IsCharDead(localPed))         flags |= PF_DEAD;
        if (iv::IsCharDucking(localPed))      flags |= PF_DUCKING;
        if (localShotNow)                     flags |= PF_SHOOTING;
        if (iv::IsCharInAir(localPed))        flags |= PF_JUMPING;
        if (iv::IsCharInMeleeCombat(localPed))flags |= PF_MELEE;
        {
            const iv::Player pid = iv::GetPlayerId();
            bool localAiming = false;
            if (!inVeh && policy::AimShootAnimPolicy::IsRangedFirearm(ps.weaponHash)) {
                localAiming = localShotNow ||
                              iv::IsPlayerTargettingAnything(pid) ||
                              iv::IsControlPressed(0u, 6u) ||
                              iv::IsControlPressed(0u, 87u);
            } else if (inVeh && policy::AimShootAnimPolicy::IsDriveByWeapon(ps.weaponHash)) {
                localAiming = localShotNow ||
                              iv::IsControlPressed(0u, 38u) ||
                              iv::IsControlPressed(0u, 183u);
            }
            if (localAiming) flags |= PF_AIMING;
        }
        if (cutscene_.AnyActive()) flags |= PF_IN_CUTSCENE;

        float speed = 0.0f;
        iv::GetCharSpeed(localPed, &speed);
        if (speed > 4.2f)      flags |= PF_ON_FOOT_SPRINT;
        else if (speed > 1.8f) flags |= PF_ON_FOOT_RUN;

        ps.vehNetId  = 0;
        ps.seatIndex = -2;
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
                    ps.seatIndex = 0;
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
        if (!inVeh) {
            if (iv::IsPedInCover(localPed)) flags |= PF_IN_COVER;
            if (iv::IsPedClimbing(localPed)) flags |= PF_CLIMBING;
            if (iv::IsPedRagdoll(localPed)) flags |= PF_RAGDOLL;
            if (ReloadPlayback::Capture(localPed, ps.weaponHash)) flags |= PF_RELOADING;
        }
        ps.flags = flags;
        if (flags & PF_MELEE) ext::CaptureMeleeTarget(localPed, ps);
        remoteSync_.Damage().WriteState(ps);
        net.SendUnreliable(MsgType::PlayerState, ps);
    }

    void SendLocalBulletShot(iv::Ped localPed, NetClient& net) {
        BulletShotPayload bs{};
        bs.shooterPlayerId = net.GetLocalPlayerId();
        iv::GetCurrentCharWeapon(localPed, &bs.weaponHash);
        iv::GetOffsetFromCharInWorldCoords(localPed, 0.15f, 0.65f, 0.45f, &bs.fromX, &bs.fromY, &bs.fromZ);
        ext::ComputeAimTarget(localPed, bs.toX, bs.toY, bs.toZ);
        net.SendUnreliable(MsgType::BulletShot, bs);
    }

    // --- HOST TICK ---
    void TickHost(uint32_t nowMs, float dt, iv::Ped localPed, NetClient& net) {
        // 0. Drain captured mission script IPL / cutscene room / scene loads and relay to Partners
        float hlx = 0, hly = 0, hlz = 0;
        iv::GetCharCoordinates(localPed, &hlx, &hly, &hlz);
        ScriptEnvSync::Instance().TickHost(nowMs, net, hlx, hly, hlz);

        // 0b. Auto-regroup Partners if a mission script teleports Host > 120m in one tick
        // (e.g., scripted dates, cab skips, interior transitions outside .cut cutscenes).
        if (hasLastHostPos_ && !cutscene_.HostActive() && iv::GetMissionFlag() &&
            !remoteSync_.Players().empty()) {
            float jumpDist = Math::Dist3D(hlx, hly, hlz, lastHostPosX_, lastHostPosY_, lastHostPosZ_);
            if (jumpDist > 120.0f && jumpDist < 20000.0f &&
                (lastAutoRegroupMs_ == 0 || (nowMs - lastAutoRegroupMs_) >= 4000u)) {
                lastAutoRegroupMs_ = nowMs;
                CoopCmdPayload rg{};
                rg.kind = static_cast<uint8_t>(CoopCmdKind::HostSwitchRegroup);
                rg.x = hlx; rg.y = hly; rg.z = hlz;
                if (iv::IsCharInAnyCar(localPed)) {
                    iv::Vehicle v = 0;
                    iv::StoreCarCharIsInNoSave(localPed, &v);
                    if (iv::DoesVehicleExist(v)) {
                        rg.netId     = vehicleSync_.AllocateHostVehNetId(v);
                        rg.flag      = rg.netId != 0 ? 1 : 0;
                        rg.seatIndex = 0;
                    }
                }
                net.SendReliable(MsgType::CoopCmd, rg);
                GCIV_LOG("WorldSync: Host mission teleport (%.0fm) -> auto-regrouping Partners to (%.1f,%.1f,%.1f)",
                         jumpDist, hlx, hly, hlz);
            }
        }
        lastHostPosX_ = hlx; lastHostPosY_ = hly; lastHostPosZ_ = hlz;
        hasLastHostPos_ = true;

        // 0c. Live Host combat/mission/HP event telemetry so watcher catches fights & deaths immediately
        if (nowMs - lastHostEventCheckMs_ >= 500u) {
            lastHostEventCheckMs_ = nowMs;
            const bool curMission = iv::GetMissionFlag();
#if defined(GCIV_DEV_TELEMETRY)
            if (curMission) missionEndTrace_.Sample(nowMs, localPed, false);
#endif
            if (curMission != lastHostMissionFlag_) {
                lastHostMissionFlag_ = curMission;
#if defined(GCIV_DEV_TELEMETRY)
                if (!curMission) {
                    uint32_t endHp = 200;
                    iv::GetCharHealth(localPed, &endHp);
                    missionEndTrace_.LogOnEnd(endHp, iv::IsCharDead(localPed));
                }
#endif
                telem::EmitEvent(net, hlx, hly, hlz, curMission ? "MISS_START" : "MISS_END");
            }
            uint32_t curHp = 200;
            iv::GetCharHealth(localPed, &curHp);
            const bool curDead = iv::IsCharDead(localPed) || curHp <= 100u;
            uint32_t combatNear = 0;
            if (curDead || curHp <= 140u || curMission) {
                iv::GetAllPedHandles(tmpPeds_);
                for (iv::Ped p : tmpPeds_) {
                    if (p == localPed || iv::IsCharDead(p)) continue;
                    if (!iv::IsPedInCombat(p) && !iv::IsCharShooting(p)) continue;
                    float px = 0, py = 0, pz = 0;
                    iv::GetCharCoordinates(p, &px, &py, &pz);
                    if (Math::Dist3D(hlx, hly, hlz, px, py, pz) <= 45.0f) ++combatNear;
                }
            }
            if (curDead && !lastHostDead_) {
                telem::EmitEvent(net, hlx, hly, hlz, "HOST_DIED enemies=%u m=%d", combatNear, curMission ? 1 : 0);
            } else if (!curDead && curHp <= 135u && (lastHostLowHpMs_ == 0 || nowMs - lastHostLowHpMs_ >= 4000u)) {
                lastHostLowHpMs_ = nowMs;
                telem::EmitEvent(net, hlx, hly, hlz, "HOST_LOW_HP hp=%u enemies=%u m=%d", curHp, combatNear, curMission ? 1 : 0);
            } else if (combatNear >= 4u && (lastHostCombatEvtMs_ == 0 || nowMs - lastHostCombatEvtMs_ >= 5000u)) {
                lastHostCombatEvtMs_ = nowMs;
                telem::EmitEvent(net, hlx, hly, hlz, "HOST_COMBAT enemies=%u hp=%u m=%d", combatNear, curHp, curMission ? 1 : 0);
            }
            lastHostDead_ = curDead;
        }

        // Capture local impacts before driver snapshots reconcile the replica.
        vehicleSync_.CheckReplicaDamage(localPed, net,
            policy::AimShootAnimPolicy::IsShotLatched(lastLocalShotMs_, nowMs), nowMs);
        // 1. Update Partner-owned vehicles smoothly on Host (e.g. Partner driving Wingman car)
        vehicleSync_.UpdateSyncedVehiclesKinematics(nowMs, dt, localPed, net, true);
        MissionVehicleSeats::Instance().PollGroupBoarding(localPed, nowMs);
        MissionVehicleSeats::Instance().Flush(net, nowMs, [this](iv::Vehicle vehicle) {
            return vehicleSync_.AllocateHostVehNetId(vehicle);
        });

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

        // 4. Latch single-frame Host NPC gunshots every tick & broadcast PedBatch at 15 Hz
        pedSync_.PollHostTrackedPedShots(nowMs);
        if (nowMs - lastPedSendMs_ >= 66) {
            lastPedSendMs_ = nowMs;
            pedSync_.SendHostPedBatch(nowMs, localPed, net);
        }

        // 5. Cutscene start / stop monitor (debounced so multi-part cutscenes never flicker stop/start)
        cutscene_.TickHostMonitor(nowMs, localPed, net);

        // 6. Co-op +0.8x mission enemy scaling (spawns matching reinforcements when Partner is connected)
        combatHelper_.TickHostEnemyScaling(nowMs, localPed, lastWorldState_);

        // 7. Open/shut car door/hood/trunk sync (throttled 700ms, closest 6 vehicles within 65m)
        vehicleSync_.PollHostVehicleOpenDoors(nowMs, hlx, hly, hlz, net);

        // 8. Shattered vehicle window sync (throttled 350ms, closest 6 vehicles within 65m)
        vehicleSync_.PollHostVehicleWindows(nowMs, hlx, hly, hlz, net);

        // 9. Host -> Partner weapon acquisition & ammo sync (throttled 500ms, slots 1..8)
        weaponSync_.TickHost(nowMs, localPed, net, !remoteSync_.Players().empty());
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

        CaptureWorldBlips(remoteSync_.Players(), ws);
        lastWorldState_ = ws;
        hasWorldState_  = true;
        net.SendUnreliable(MsgType::WorldState, ws);
    }

    // --- PARTNER TICK ---
    void TickPartner(uint32_t nowMs, float dt, iv::Ped localPed, NetClient& net, CharStudio& studio, const ClientConfig& cfg) {
        // 1. Clean World: zero ambient density + safe pruning of un-synced ambient entities
        if (cfg.cleanWorld) {
            iv::SetCarDensityMultiplier(0.0f);
            iv::SetRandomCarDensityMultiplier(0.0f);
            iv::SetParkedCarDensityMultiplier(0.0f);
            iv::SetPedDensityMultiplier(0.0f);
            iv::SetScenarioPedDensityMultiplier(0.0f, 0.0f);

            if (nowMs - lastCleanWorldMs_ >= 400) {
                lastCleanWorldMs_ = nowMs;
                AmbientWorldPruner::Hooks pruneHooks;
                pruneHooks.collectKeepPeds = [this](std::unordered_set<iv::Ped>& keep) {
                    remoteSync_.CollectReservedPeds(keep);
                    for (const auto& kv : pedSync_.PartnerPeds()) {
                        if (kv.second.handle != 0) keep.insert(kv.second.handle);
                    }
                };
                pruneHooks.collectKeepVehicles = [this](std::unordered_set<iv::Vehicle>& keep) {
                    if (reloadRide_.active && reloadRide_.handle != 0) keep.insert(reloadRide_.handle);
                    for (const auto& kv : vehicleSync_.PartnerVehicles()) {
                        if (kv.second.handle != 0) keep.insert(kv.second.handle);
                    }
                };
                ambientPruner_.Prune(localPed, pruneHooks, tmpPeds_, tmpVehs_);
            }
        }

        // Pause ambient car/ped RequestModel floods while local MP character or remote player model is loading
        const bool pauseAmbientStreams = studio.HasPendingModelLoad() || remoteSync_.HasPendingModelLoad();

        // Capture locally attributed damage before applying the next host snapshot.
        vehicleSync_.CheckReplicaDamage(localPed, net,
            policy::AimShootAnimPolicy::IsShotLatched(lastLocalShotMs_, nowMs), nowMs);

        // 2. Smooth synced vehicle update + Partner-driven vehicle upstream sync
        IVHooks::Instance().SetTickPhase("world.P_Veh");
        vehicleSync_.UpdateSyncedVehiclesKinematics(nowMs, dt, localPed, net, false, pauseAmbientStreams, &reloadRide_);
        vehicleSync_.MaybeSendPartnerDrivenVehicle(nowMs, localPed, net);

        // 3. Synced mission/combat peds + Partner combat damage detection
        IVHooks::Instance().SetTickPhase("world.P_Ped");
        pedSync_.UpdatePartnerSyncedPeds(nowMs, dt, localPed, net, pauseAmbientStreams);

        // 4b. Flush any queued Host -> Partner weapon grants once out of cutscene/model-swap
        IVHooks::Instance().SetTickPhase("world.P_Wpn");
        weaponSync_.TickPartner(nowMs, localPed, cutscene_.AnyActive(), studio.HasPendingModelLoad(),
                                [this](const std::string& m) { Notify(m); });

        // 5. Prevent Partner from dying & breaking mission flow (GTA V-style instant co-op revive)
        IVHooks::Instance().SetTickPhase("world.P_Cmb");
        combatHelper_.TickPartnerDeathGuard(nowMs, localPed, remoteSync_.Damage().HasRecentHit(nowMs));

        // 5b. Non-blocking Partner scripted mission object streaming/spawning
        IVHooks::Instance().SetTickPhase("world.P_Env");
        {
            float plx = 0, ply = 0, plz = 0;
            iv::GetCharCoordinates(localPed, &plx, &ply, &plz);
            ScriptEnvSync::Instance().TickPartner(nowMs, plx, ply, plz, cutscene_.PartnerIn(), &net);
        }
        IVHooks::Instance().SetTickPhase("world.Tick");

        // 6. Partner cutscene standby is managed by OnCutsceneEvent (crash-safe)
    }

    ToastFn toastFn_;

    VehicleSyncHelper vehicleSync_;
    PedSyncHelper     pedSync_;

    // Host authoritative net-id counter (shared by vehicle & ped allocators)
    uint32_t nextNetId_ = policy::HotReloadRidePolicy::kFirstHostNetId;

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
    policy::WantedPolicy wantedPolicy_;
    policy::LatestSequence worldStamp_;
    uint32_t worldStampHost_ = 0;
    CombatCoopHelper         combatHelper_;
    WeaponSyncHelper         weaponSync_;
    ReloadRideHandoff        reloadRide_{};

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
            pedSync_.HostPedNetToHandle(), pedSync_.PartnerPeds(), missionBlips_.Blips(), lastWorldState_, deepCounters_,
            nowMs, localPed, net, MakeTelemetryHooks(), tmpPeds_, tmpVehs_);
    }
#endif

    telem::DeepCounters deepCounters_{};
    uint32_t lastPlayerSendMs_     = 0;
    uint32_t lastShotSentMs_       = 0;
    uint32_t lastLocalShotMs_      = 0;
    uint32_t lastWorldSendMs_      = 0;
    uint32_t lastVehSendMs_        = 0;
    uint32_t lastPedSendMs_        = 0;
    uint32_t lastCleanWorldMs_     = 0;
    uint32_t lastSyncTelemMs_      = 0;
    uint32_t lastDeepTelemMs_      = 0;
    bool     hasLastHostPos_       = false;
    float    lastHostPosX_         = 0.0f, lastHostPosY_ = 0.0f, lastHostPosZ_ = 0.0f;
    uint32_t lastAutoRegroupMs_    = 0;
    uint32_t lastHostEventCheckMs_ = 0;
    uint32_t lastHostLowHpMs_      = 0;
    uint32_t lastHostCombatEvtMs_  = 0;
    bool     lastHostMissionFlag_  = false;
#if defined(GCIV_DEV_TELEMETRY)
    MissionEndTrace missionEndTrace_;
#endif
    bool     lastHostDead_         = false;
    uint32_t hostPlayerId_         = 0;
    bool     localIsHost_          = false;
    std::unordered_map<uint32_t, std::string> knownNames_;
};

} // namespace gciv
