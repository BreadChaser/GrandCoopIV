#pragma once

#include "char_studio.hpp"
#include "config.hpp"
#include "deep_telemetry.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "script_env_sync.hpp"
#include "world_sync_ext.hpp"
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

namespace Math {

inline float Clamp(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline float DistSq3D(float ax, float ay, float az, float bx, float by, float bz) {
    float dx = ax - bx, dy = ay - by, dz = az - bz;
    return dx * dx + dy * dy + dz * dz;
}

inline float Dist3D(float ax, float ay, float az, float bx, float by, float bz) {
    return std::sqrt(DistSq3D(ax, ay, az, bx, by, bz));
}

inline float Lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

inline float LerpAngleDeg(float a, float b, float t) {
    float diff = std::fmod(b - a + 540.0f, 360.0f) - 180.0f;
    return std::fmod(a + diff * t + 360.0f, 360.0f);
}

inline void QuatNormalize(float& x, float& y, float& z, float& w) {
    float len = std::sqrt(x * x + y * y + z * z + w * w);
    if (len < 1e-6f) {
        x = 0.0f; y = 0.0f; z = 0.0f; w = 1.0f;
        return;
    }
    float inv = 1.0f / len;
    x *= inv; y *= inv; z *= inv; w *= inv;
}

inline void QuatSlerp(float ax, float ay, float az, float aw,
                      float bx, float by, float bz, float bw,
                      float t,
                      float& ox, float& oy, float& oz, float& ow) {
    float dot = ax * bx + ay * by + az * bz + aw * bw;
    if (dot < 0.0f) {
        bx = -bx; by = -by; bz = -bz; bw = -bw;
        dot = -dot;
    }
    if (dot > 0.9995f) {
        ox = Lerp(ax, bx, t);
        oy = Lerp(ay, by, t);
        oz = Lerp(az, bz, t);
        ow = Lerp(aw, bw, t);
        QuatNormalize(ox, oy, oz, ow);
        return;
    }
    dot = Clamp(dot, -1.0f, 1.0f);
    float theta0 = std::acos(dot);
    float theta  = theta0 * t;
    float sinT   = std::sin(theta);
    float sinT0  = std::sin(theta0);
    float s0 = std::cos(theta) - dot * sinT / sinT0;
    float s1 = sinT / sinT0;
    ox = s0 * ax + s1 * bx;
    oy = s0 * ay + s1 * by;
    oz = s0 * az + s1 * bz;
    ow = s0 * aw + s1 * bw;
    QuatNormalize(ox, oy, oz, ow);
}

} // namespace Math

struct RemotePlayer {
    uint32_t           playerId = 0;
    std::string        username;
    bool               isHost = false;
    uint8_t            episode = 0;

    PlayerStatePayload state{};
    bool               hasState = false;
    uint32_t           lastStateMs = 0;

    iv::Ped            ped = 0;
    iv::Blip           blip = 0;
    iv::Blip           coordBlip = 0;
    uint32_t           lastCoordBlipMs = 0;
    uint32_t           spawnedModel = 0;
    uint32_t           streamingModel = 0;
    uint32_t           streamStartMs = 0;
    uint32_t           nextSpawnTryMs = 0;
    bool               fallbackToMp = false;
    bool               loggedFirstState = false;
    uint32_t           lastDiagLogMs = 0;
    uint32_t           appliedProfileVer = 0;
    uint32_t           lastWeapon = 0;
    uint32_t           lastTaskMs = 0;
    ext::PlayerPoseRing poses;
    bool               lastCollisionRelaxed = false;
    bool               lastJumping = false;
};

struct SyncedVehicleEntry {
    uint32_t          netId = 0;
    SyncedVehicleData data{};
    uint32_t          lastRecvMs = 0;
    iv::Vehicle       handle = 0;
    uint32_t          streamingModel = 0;
    uint32_t          streamStartMs = 0;
    uint32_t          nextSpawnTryMs = 0;
    bool              lastLightsOn = false;
    bool              lastEngineOn = false;
    bool              lastSirenOn = false;
    bool              lastDoorsLocked = false;
    uint8_t           lastC1 = 255, lastC2 = 255, lastC3 = 255, lastC4 = 255;
    uint32_t          lastLightRefreshMs = 0;
    uint32_t          lastKnownHealth = 1000;
    float             lastAppliedEngineHealth = 1000.0f;
    uint8_t           lastAppliedDamageMask = 0;
    ext::VehiclePoseRing poses;
};

struct SyncedPedEntry {
    uint32_t      netId = 0;
    SyncedPedData data{};
    uint32_t      lastRecvMs = 0;
    iv::Ped       handle = 0;
    uint32_t      streamingModel = 0;
    uint32_t      streamStartMs = 0;
    uint32_t      nextSpawnTryMs = 0;
    uint32_t      lastWeapon = 0;
    uint32_t      lastKnownHealth = 200;
    uint32_t      lastTaskMs = 0;
    uint32_t      lastMoveTaskMs = 0;
    uint32_t      hitReactUntilMs = 0;
    uint32_t      lethalHitMs = 0;
    ext::PedPoseRing poses;
};

class WorldSync {
public:
    using ToastFn = std::function<void(const std::string&)>;

    void SetToastCallback(ToastFn fn) { toastFn_ = std::move(fn); }

    void ResetAll() {
        CleanupRemotePlayers();
        CleanupPartnerEntities();
        CleanupSyncedBlips();
        hostVehHandleToNet_.clear();
        hostVehNetToHandle_.clear();
        hostVehOwners_.clear();
        hostVehKinPrev_.clear();
        hostWingmanNets_.clear();
        hostPedHandleToNet_.clear();
        hostPedNetToHandle_.clear();
        partnerDrivenNets_.clear();

        if (partnerInCutscene_ || partnerCutsceneStage_ != 0) {
            if (partnerCutsceneStage_ == 3 || partnerCutsceneStage_ == 4) {
                if (iv::HasCutsceneFinished()) {
                    iv::ClearCutscene();
                }
            }
            if (partnerCutsceneStreamingStoryModel_ != 0) {
                iv::MarkModelAsNoLongerNeeded(partnerCutsceneStreamingStoryModel_);
                partnerCutsceneStreamingStoryModel_ = 0;
            }
            iv::SetPlayerInvincible(iv::GetPlayerId(), false);
            partnerInCutscene_ = false;
            partnerCutsceneStage_ = 0;
            partnerCutsceneSwappedModel_ = false;
            partnerCutsceneName_.clear();
        }
        hostCutsceneEndPendingMs_ = 0;
        if (fadeRegroup_.active || !iv::IsScreenFadedIn()) {
            iv::DoScreenFadeIn(250);
            iv::SetPlayerControl(iv::GetPlayerId(), true);
            fadeRegroup_.active = false;
        }
        iv::SetCarDensityMultiplier(1.0f);
        iv::SetRandomCarDensityMultiplier(1.0f);
        iv::SetParkedCarDensityMultiplier(1.0f);
        iv::SetPedDensityMultiplier(1.0f);
        iv::SetScenarioPedDensityMultiplier(1.0f, 1.0f);
        hostCutsceneActive_ = false;
        hostCutsceneName_.clear();
        hasWorldState_ = false;
        iv::ReleaseWeather();
        iv::ReleaseTimeOfDay();
        explosionHelper_.Reset();
        radioHelper_.Reset();
        wantedGuard_.Clear();
        ScriptEnvSync::Instance().ResetSession();
    }

    // --- Roster Events ---
    void OnPlayerJoin(const PlayerJoinPayload& p, uint32_t localId) {
        if (p.playerId == 0 || p.playerId == localId) return;
        char nameBuf[33] = {};
        std::memcpy(nameBuf, p.username, 32);
        std::string newName = nameBuf[0] ? nameBuf : ("Player " + std::to_string(p.playerId));
        // Evict any stale ghost entry with the same username (e.g. if PlayerLeave was missed during pause)
        for (auto it = remotePlayers_.begin(); it != remotePlayers_.end(); ) {
            if (it->first != p.playerId && !it->second.username.empty() && it->second.username == newName) {
                GCIV_LOG("WorldSync: Evicting stale ghost clone id=%u ('%s') replaced by id=%u",
                         it->first, it->second.username.c_str(), p.playerId);
                DestroyRemotePlayerVisuals(it->second);
                it = remotePlayers_.erase(it);
            } else {
                ++it;
            }
        }
        auto& rp = remotePlayers_[p.playerId];
        rp.playerId = p.playerId;
        rp.username = newName;
        rp.isHost   = (p.isHost != 0);
        rp.episode  = p.episode;
        Notify(rp.username + " joined the co-op session.");
        GCIV_LOG("WorldSync: PlayerJoin id=%u name='%s' host=%d", rp.playerId, rp.username.c_str(), rp.isHost ? 1 : 0);
    }

    void OnPlayerLeave(uint32_t playerId) {
        auto it = remotePlayers_.find(playerId);
        if (it == remotePlayers_.end()) return;
        std::string name = it->second.username;
        DestroyRemotePlayerVisuals(it->second);
        remotePlayers_.erase(it);
        Notify(name + " left the session.");
    }

    void OnRoleUpdate(uint32_t newHostId) {
        for (auto& kv : remotePlayers_) {
            kv.second.isHost = (kv.first == newHostId);
            if (iv::DoesBlipExist(kv.second.blip)) {
                iv::ChangeBlipColour(kv.second.blip, kv.second.isHost ? 5 : 3);
            }
        }
        // Clear old partner-side caches if becoming Host
        if (newHostId != 0) {
            CleanupSyncedBlips();
        }
    }

    // --- Incoming Gameplay Packets ---
    void OnPlayerState(const PlayerStatePayload& ps, uint32_t localId, uint32_t nowMs) {
        if (ps.playerId == 0 || ps.playerId == localId) return;
        auto& rp = remotePlayers_[ps.playerId];
        if (rp.playerId == 0) {
            rp.playerId = ps.playerId;
            rp.username = "Player " + std::to_string(ps.playerId);
        }
        rp.state       = ps;
        rp.hasState    = true;
        rp.lastStateMs = nowMs;
        rp.episode     = ps.episode;
        if (!rp.loggedFirstState) {
            rp.loggedFirstState = true;
            GCIV_LOG("WorldSync: First PlayerState id=%u '%s' pos=(%.1f,%.1f,%.1f) model=0x%08X veh=%u flags=0x%X",
                     rp.playerId, rp.username.c_str(), ps.posX, ps.posY, ps.posZ,
                     ps.modelHash, ps.vehNetId, ps.flags);
        }

        ext::RemotePlayerPose pose{};
        pose.posX    = ps.posX;
        pose.posY    = ps.posY;
        pose.posZ    = ps.posZ;
        pose.velX    = ps.velX;
        pose.velY    = ps.velY;
        pose.velZ    = ps.velZ;
        pose.heading = ps.heading;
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
        const bool inCutscene = hostCutsceneActive_ || partnerInCutscene_;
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
        SyncPartnerMissionBlips(ws);
    }

    void OnVehicleBatch(const VehicleBatchPayload& batch, uint32_t senderId, uint32_t localId, bool isHost, uint32_t nowMs) {
        uint8_t cnt = std::min<uint8_t>(batch.count, MAX_VEHICLES_PER_BATCH);

        if (isHost) {
            // Host accepts non-snapshot updates ONLY for Partner-owned vehicles (Wingman / Partner-driven cars)
            if (batch.isFullSnapshot != 0 || senderId == localId) return;
            for (uint8_t i = 0; i < cnt; ++i) {
                const auto& vd = batch.vehicles[i];
                if (vd.netId == 0) continue;
                hostVehOwners_[vd.netId] = senderId;
                auto& entry = partnerVehicles_[vd.netId];
                entry.netId      = vd.netId;
                entry.data       = vd;
                entry.data.ownerPlayerId = senderId;
                entry.lastRecvMs = nowMs;
                PushVehiclePose(entry, vd, nowMs);
                auto hit = hostVehNetToHandle_.find(vd.netId);
                if (hit != hostVehNetToHandle_.end() && iv::DoesVehicleExist(hit->second)) {
                    entry.handle = hit->second;
                }
            }
            return;
        }

        // Partner mode: ingest authoritative Host vehicles (avoid bloating map during cutscenes!)
        lastAnyVehBatchRecvMs_ = nowMs;
        for (uint8_t i = 0; i < cnt; ++i) {
            const auto& vd = batch.vehicles[i];
            if (vd.netId == 0) continue;
            if (partnerInCutscene_ && partnerVehicles_.find(vd.netId) == partnerVehicles_.end()) continue;
            auto& entry = partnerVehicles_[vd.netId];
            entry.netId      = vd.netId;
            entry.data       = vd;
            entry.lastRecvMs = nowMs;
            PushVehiclePose(entry, vd, nowMs);
        }
    }

    void OnPedBatch(const PedBatchPayload& batch, bool isHost, uint32_t nowMs) {
        if (isHost) return;
        lastAnyPedBatchRecvMs_ = nowMs;
        uint8_t cnt = std::min<uint8_t>(batch.count, MAX_PEDS_PER_BATCH);
        for (uint8_t i = 0; i < cnt; ++i) {
            const auto& pd = batch.peds[i];
            if (pd.netId == 0) continue;
            if (partnerInCutscene_ && partnerPeds_.find(pd.netId) == partnerPeds_.end()) continue;
            auto& entry = partnerPeds_[pd.netId];
            entry.netId      = pd.netId;
            entry.data       = pd;
            entry.lastRecvMs = nowMs;
            PushPedPose(entry, pd, nowMs);
        }
    }

    void OnBulletShot(const BulletShotPayload& bs, uint32_t localId) {
        if (bs.shooterPlayerId == localId) return;
        iv::FireSingleBullet(bs.fromX, bs.fromY, bs.fromZ, bs.toX, bs.toY, bs.toZ, 1);
        auto it = remotePlayers_.find(bs.shooterPlayerId);
        if (it != remotePlayers_.end()) {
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
            auto it = hostVehNetToHandle_.find(dmg.targetNetId);
            if (it != hostVehNetToHandle_.end() && iv::DoesVehicleExist(it->second)) {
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
            auto it = hostPedNetToHandle_.find(dmg.targetNetId);
            if (it != hostPedNetToHandle_.end() && iv::DoesCharExist(it->second)) {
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
        if (ce.active != 0) {
            if (!cfg.cutsceneSync) return;
            char nameBuf[49] = {};
            std::memcpy(nameBuf, ce.cutsceneName, 48);
            if (!policy::CutsceneNamePolicy::IsValidCutsceneName(nameBuf)) {
                GCIV_LOG("WorldSync: Dropped invalid/non-printable cutscene name from wire");
                return;
            }
            std::string reqName(nameBuf);

            // Ignore duplicate start for the exact cutscene already loading/playing
            if (partnerInCutscene_ && partnerCutsceneName_ == reqName &&
                partnerCutsceneStage_ >= 1 && partnerCutsceneStage_ <= 5) {
                GCIV_LOG("WorldSync: Ignoring duplicate start for cutscene '%s'", nameBuf);
                return;
            }

            if (fadeRegroup_.active) {
                fadeRegroup_.active = false;
            }
            pendingRegroupAfterCutscene_.active = false;

            // If another cutscene is currently loading/playing, NEVER call StopCutscene (0x50FF1428 crashes!)
            // or ClearCutscene + ChangePlayerModel on the same frame! Advance state BEFORE clearing.
            if (partnerCutsceneStage_ == 3 || partnerCutsceneStage_ == 4) {
                queuedCutscenePending_  = true;
                queuedCutsceneName_     = reqName;
                queuedCutsceneX_        = ce.posX;
                queuedCutsceneY_        = ce.posY;
                queuedCutsceneZ_        = ce.posZ;
                partnerCutsceneReadyMs_ = nowMs + 100;
                partnerCutsceneStage_   = 6;
                GCIV_LOG("WorldSync: Switching cutscene -> safely clearing '%s' before '%s'",
                         partnerCutsceneName_.c_str(), nameBuf);
                return;
            }
            if (partnerCutsceneStage_ == 6 || partnerCutsceneStage_ == 7 || partnerCutsceneStage_ == 8) {
                queuedCutscenePending_ = true;
                queuedCutsceneName_    = reqName;
                queuedCutsceneX_       = ce.posX;
                queuedCutsceneY_       = ce.posY;
                queuedCutsceneZ_       = ce.posZ;
                GCIV_LOG("WorldSync: Queued next cutscene '%s' while previous teardown finishes", nameBuf);
                return;
            }

            StartPartnerCutsceneSequence(reqName, ce.posX, ce.posY, ce.posZ, studio, nowMs);
        } else {
            // ALWAYS record that Host ended the cutscene (fixes Stage 6 race condition where STOP
            // arriving during Stage 6's 250ms settle left partnerCutsceneHostEnded_==false and
            // trapped Partner forever in Stage 5 black-screen standby!).
            partnerCutsceneHostEnded_ = true;
            queuedCutscenePending_ = false;
            queuedCutsceneName_.clear();

            if (cfg.autoFollowHost) {
                pendingRegroupAfterCutscene_.active    = true;
                pendingRegroupAfterCutscene_.x         = ce.posX;
                pendingRegroupAfterCutscene_.y         = ce.posY;
                pendingRegroupAfterCutscene_.z         = ce.posZ;
                pendingRegroupAfterCutscene_.vehNetId  = (ce.hostInVehicle != 0) ? ce.hostVehNetId : 0;
                pendingRegroupAfterCutscene_.seatIndex = ce.freeSeatIndex;
            } else {
                pendingRegroupAfterCutscene_.active = false;
            }

            if (partnerCutsceneStage_ == 3 || partnerCutsceneStage_ == 4) {
                // NEVER call ClearCutscene/ClearNamedCutscene while !HasCutsceneFinished() — GTA IV hangs!
                // Wait until HasCutsceneFinished() becomes true (Partner presses Backspace/Space or it ends naturally).
                partnerCutsceneHostEnded_ = true;
                if (partnerCutsceneStage_ == 4 && iv::HasCutsceneFinished()) {
                    partnerCutsceneReadyMs_ = nowMs + 250;
                    partnerCutsceneStage_   = 6;
                }
                GCIV_LOG("WorldSync: Host ended/skipped cutscene '%s' -> waiting for native finish/Backspace skip (no force-clear)",
                         partnerCutsceneName_.c_str());
            } else if (partnerCutsceneStage_ == 1 || partnerCutsceneStage_ == 2 || partnerCutsceneStage_ == 5) {
                if (partnerCutsceneStreamingStoryModel_ != 0) {
                    iv::MarkModelAsNoLongerNeeded(partnerCutsceneStreamingStoryModel_);
                    partnerCutsceneStreamingStoryModel_ = 0;
                }
                partnerCutsceneReadyMs_ = nowMs + 350;
                partnerCutsceneStage_   = 7;
                GCIV_LOG("WorldSync: Host ended cutscene '%s' -> staged restore",
                         partnerCutsceneName_.c_str());
            } else if (partnerCutsceneStage_ == 0) {
                if (pendingRegroupAfterCutscene_.active) {
                    pendingRegroupAfterCutscene_.active = false;
                    BeginFadeRegroup(pendingRegroupAfterCutscene_.x, pendingRegroupAfterCutscene_.y,
                                     pendingRegroupAfterCutscene_.z, pendingRegroupAfterCutscene_.vehNetId,
                                     pendingRegroupAfterCutscene_.seatIndex, nowMs);
                }
            }
        }
    }

    // Smooth fade regroup (with hard 2.5s timeout so screen NEVER stays faded out)
    void BeginFadeRegroup(float x, float y, float z, uint32_t vehNetId, int8_t seatIdx, uint32_t nowMs) {
        fadeRegroup_.active    = true;
        fadeRegroup_.stage     = 0;
        fadeRegroup_.startMs   = nowMs;
        fadeRegroup_.x         = x;
        fadeRegroup_.y         = y;
        fadeRegroup_.z         = z;
        fadeRegroup_.vehNetId  = vehNetId;
        fadeRegroup_.seatIndex = seatIdx;
        iv::DoScreenFadeOut(250);
    }

    // --- Main Per-Tick Update ---
    void Tick(uint32_t nowMs, float dt, NetClient& net, CharStudio& studio, const ClientConfig& cfg) {
        if (!net.IsConnected()) return;

        iv::Ped localPed = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(localPed)) return;

        const bool isHost = net.IsHost();

        // 1. Update smooth fade regroup state machine (if active)
        TickFadeRegroup(nowMs, localPed);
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
        UpdateRemotePlayers(nowMs, dt, localPed, studio, net, isHost);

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
        if (netId == 0) return 0;
        if (isHost) {
            auto it = hostVehNetToHandle_.find(netId);
            if (it != hostVehNetToHandle_.end() && iv::DoesVehicleExist(it->second)) return it->second;
        }
        auto pit = partnerVehicles_.find(netId);
        if (pit != partnerVehicles_.end() && iv::DoesVehicleExist(pit->second.handle)) return pit->second.handle;
        return 0;
    }

    uint32_t GetNetIdForLocalVehicle(iv::Vehicle veh, bool isHost) const {
        if (veh == 0) return 0;
        if (isHost) {
            auto it = hostVehHandleToNet_.find(veh);
            if (it != hostVehHandleToNet_.end()) return it->second;
        }
        for (const auto& kv : partnerVehicles_) {
            if (kv.second.handle == veh) return kv.first;
        }
        return 0;
    }

    // Register a Host-spawned Wingman vehicle so it gets prioritized in VehicleBatch
    uint32_t RegisterHostWingmanVehicle(iv::Vehicle veh, uint32_t ownerPlayerId) {
        if (!iv::DoesVehicleExist(veh)) return 0;
        uint32_t netId = AllocateHostVehNetId(veh);
        hostVehOwners_[netId] = ownerPlayerId;
        hostWingmanNets_.insert(netId);
        return netId;
    }

    const RemotePlayer* GetHostRemotePlayer() const {
        for (const auto& kv : remotePlayers_) {
            if (kv.second.isHost) return &kv.second;
        }
        return nullptr;
    }

    const std::unordered_map<uint32_t, RemotePlayer>& GetRemotePlayers() const { return remotePlayers_; }
    const WorldStatePayload& GetLastWorldState() const { return lastWorldState_; }
    bool HasWorldState() const { return hasWorldState_; }

    // True while any story cutscene is running (host-driven, partner-driven,
    // or a local cutscene that has loaded but not finished). The HUD uses this
    // to hide co-op elements over cutscenes.
    bool IsCutsceneActive() const {
        return hostCutsceneActive_ || partnerInCutscene_ ||
               (iv::HasCutsceneLoaded() && !iv::HasCutsceneFinished());
    }
    bool IsPartnerWaitingToSkipCutscene() const {
        return partnerInCutscene_ && partnerCutsceneHostEnded_ &&
               (partnerCutsceneStage_ == 3 || partnerCutsceneStage_ == 4);
    }
    bool IsPartnerWaitingForHostCutscene() const {
        return partnerInCutscene_ && !partnerCutsceneHostEnded_ &&
               partnerCutsceneStage_ == 5;
    }

    size_t GetSyncedVehicleCount(bool isHost) const {
        return isHost ? hostVehNetToHandle_.size() : partnerVehicles_.size();
    }
    size_t GetSyncedPedCount(bool isHost) const {
        return isHost ? hostPedNetToHandle_.size() : partnerPeds_.size();
    }

    // --- Clear-wanted broadcast & extended CoopCmd dispatch ---
    void ClearWantedAll(NetClient& net, uint32_t nowMs) {
        ext::BroadcastClearWanted(net, nowMs, wantedGuard_);
    }

    void OnSysSyncCmd(const char* sysPayload, const CoopCmdPayload& cmd, bool isHost) {
        if (isHost) return;
        ScriptEnvSync::Instance().ApplyOnPartner(sysPayload, cmd, partnerInCutscene_);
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
        for (const auto& kv : remotePlayers_) {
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
                 static_cast<unsigned>(remotePlayers_.size()));
        for (const auto& kv : remotePlayers_) {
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
            statsCmd.netId = static_cast<uint32_t>(remotePlayers_.size());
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
                noteCmd.netId = static_cast<uint32_t>(remotePlayers_.size());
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

    uint32_t AllocateHostVehNetId(iv::Vehicle veh) {
        auto it = hostVehHandleToNet_.find(veh);
        if (it != hostVehHandleToNet_.end()) return it->second;
        uint32_t id = nextNetId_++;
        hostVehHandleToNet_[veh] = id;
        hostVehNetToHandle_[id]  = veh;
        return id;
    }

    uint32_t AllocateHostPedNetId(iv::Ped ped) {
        auto it = hostPedHandleToNet_.find(ped);
        if (it != hostPedHandleToNet_.end()) return it->second;
        uint32_t id = nextNetId_++;
        hostPedHandleToNet_[ped] = id;
        hostPedNetToHandle_[id]  = ped;
        return id;
    }

    static void PushVehiclePose(SyncedVehicleEntry& e, const SyncedVehicleData& vd, uint32_t nowMs) {
        ext::VehiclePose vp{};
        vp.posX = vd.posX;
        vp.posY = vd.posY;
        vp.posZ = vd.posZ;
        vp.velX = vd.velX;
        vp.velY = vd.velY;
        vp.velZ = vd.velZ;
        vp.qx = vd.qx;
        vp.qy = vd.qy;
        vp.qz = vd.qz;
        vp.qw = vd.qw;
        e.poses.Push(vp, nowMs);
    }

    static void PushPedPose(SyncedPedEntry& e, const SyncedPedData& pd, uint32_t nowMs) {
        ext::PedPose pp{};
        pp.posX    = pd.posX;
        pp.posY    = pd.posY;
        pp.posZ    = pd.posZ;
        pp.velX    = pd.velX;
        pp.velY    = pd.velY;
        pp.velZ    = pd.velZ;
        pp.heading = pd.heading;
        e.poses.Push(pp, nowMs);
    }

    // Priority anchors for Host entity batches: the Host plus every connected
    // remote player, so sync priority follows where the humans actually are.
    void CollectPlayerAnchors(std::vector<policy::EntityPriorityRanker::PlayerAnchor>& out) const {
        out.clear();
        out.reserve(remotePlayers_.size() + 1);
        for (const auto& kv : remotePlayers_) {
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
        if (partnerInCutscene_ || hostCutsceneActive_) flags |= PF_IN_CUTSCENE;

        float speed = 0.0f;
        iv::GetCharSpeed(localPed, &speed);
        if (speed > 4.2f)      flags |= PF_ON_FOOT_SPRINT;
        else if (speed > 1.8f) flags |= PF_ON_FOOT_RUN;

        ps.vehNetId  = 0;
        ps.seatIndex = -1;
        if (iv::IsCharInAnyCar(localPed)) {
            flags |= PF_IN_VEHICLE;
            iv::Vehicle veh = 0;
            iv::StoreCarCharIsInNoSave(localPed, &veh);
            if (iv::DoesVehicleExist(veh)) {
                ps.vehNetId = isHost ? AllocateHostVehNetId(veh) : GetNetIdForLocalVehicle(veh, false);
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

    // --- Remote Player Spawning, Smooth Interpolation & Nametags ---
    void UpdateRemotePlayers(uint32_t nowMs, float dt, iv::Ped localPed, CharStudio& studio, NetClient& net, bool isHost) {
        float lx = 0, ly = 0, lz = 0;
        iv::GetCharCoordinates(localPed, &lx, &ly, &lz);

        // Evict any ghost remote player whose PlayerLeave packet was dropped while paused/loading
        if (!IsCutsceneActive()) {
            for (auto it = remotePlayers_.begin(); it != remotePlayers_.end(); ) {
                RemotePlayer& rp = it->second;
                if (rp.hasState && nowMs > rp.lastStateMs && (nowMs - rp.lastStateMs) > 25000) {
                    GCIV_LOG("WorldSync: Evicting stale ghost remote id=%u '%s' (no state for %ums)",
                             rp.playerId, rp.username.c_str(), nowMs - rp.lastStateMs);
                    DestroyRemotePlayerVisuals(rp);
                    it = remotePlayers_.erase(it);
                } else {
                    ++it;
                }
            }
        }

        for (auto& kv : remotePlayers_) {
            RemotePlayer& rp = kv.second;
            if (!rp.hasState) continue;

            // Desired model: custom MP character if Partner has enabled profile, else state.modelHash.
            // IMPORTANT: Never pass "player" (0x6F0783F5) to CreateChar for a remote ped: GTA IV's
            // CPlayerPed model expects CPlayerInfo wardrobe buffers and crashes in render memcpy
            // when spawned as an NPC ped (especially after local player switches to M_Y_Multiplayer).
            uint32_t profVer = 0;
            const CharProfilePayload* prof = studio.GetRemoteProfile(rp.playerId, &profVer);
            uint32_t desiredModel = rp.state.modelHash;
            bool useProfile = (prof != nullptr && !rp.isHost && prof->enabled != 0);
            if (useProfile) {
                desiredModel = CharStudio::ModelHashForProfile(*prof, rp.episode);
            }
            if (desiredModel == iv::Models::PLAYER_NIKO || desiredModel == iv::Joaat("player")) {
                uint32_t safeRep = 0;
                if (rp.episode == 1 && iv::IsModelInCdimage(iv::Joaat("ig_johnnybiker"))) {
                    safeRep = iv::Joaat("ig_johnnybiker");
                } else if (rp.episode == 2 && iv::IsModelInCdimage(iv::Joaat("ig_luis"))) {
                    safeRep = iv::Joaat("ig_luis");
                } else if (iv::IsModelInCdimage(iv::Joaat("ig_niko"))) {
                    safeRep = iv::Joaat("ig_niko");
                } else {
                    safeRep = iv::Models::MultiplayerMale();
                }
                desiredModel = safeRep;
            }
            if (desiredModel == 0 || !iv::IsModelInCdimage(desiredModel) || !iv::IsThisModelAPed(desiredModel)) {
                desiredModel = iv::Models::MultiplayerMale();
            }
            if (rp.fallbackToMp) {
                uint32_t lightPed = iv::Joaat("m_m_business_02");
                if (desiredModel == iv::Models::MultiplayerMale() &&
                    iv::IsModelInCdimage(lightPed) && iv::IsThisModelAPed(lightPed)) {
                    desiredModel = lightPed;
                } else {
                    desiredModel = iv::Models::MultiplayerMale();
                }
            }

            float distToState = Math::Dist3D(lx, ly, lz, rp.state.posX, rp.state.posY, rp.state.posZ);

            // If partner is far away (>220m), avoid pinning a mission ped in an unstreamed chunk;
            // keep a live coord blip on the minimap instead so they are always visible on radar.
            if (distToState > 220.0f) {
                if (iv::DoesCharExist(rp.ped)) {
                    DestroyRemotePlayerVisuals(rp);
                }
                if (!iv::DoesBlipExist(rp.coordBlip) || (nowMs - rp.lastCoordBlipMs >= 750)) {
                    if (iv::DoesBlipExist(rp.coordBlip)) {
                        iv::RemoveBlip(rp.coordBlip);
                        rp.coordBlip = 0;
                    }
                    iv::Blip cb = 0;
                    iv::AddBlipForCoord(rp.state.posX, rp.state.posY, rp.state.posZ, &cb);
                    if (iv::DoesBlipExist(cb)) {
                        iv::ChangeBlipColour(cb, rp.isHost ? 5 : 3);
                        iv::ChangeBlipScale(cb, 0.85f);
                        iv::ChangeBlipNameFromAscii(cb, rp.username.c_str());
                        iv::SetBlipAsFriendly(cb, true);
                        iv::SetBlipAsShortRange(cb, false);
                        rp.coordBlip = cb;
                    }
                    rp.lastCoordBlipMs = nowMs;
                }
                continue;
            }

            // Within spawn range: remove coord blip once ped exists (or keep it while streaming)
            if (iv::DoesCharExist(rp.ped) && rp.spawnedModel != desiredModel) {
                DestroyRemotePlayerVisuals(rp);
            }

            if (!iv::DoesCharExist(rp.ped)) {
                // Keep a radar blip alive even while waiting for model stream / spawn
                if (!iv::DoesBlipExist(rp.coordBlip) || (nowMs - rp.lastCoordBlipMs >= 750)) {
                    if (iv::DoesBlipExist(rp.coordBlip)) {
                        iv::RemoveBlip(rp.coordBlip);
                        rp.coordBlip = 0;
                    }
                    iv::Blip cb = 0;
                    iv::AddBlipForCoord(rp.state.posX, rp.state.posY, rp.state.posZ, &cb);
                    if (iv::DoesBlipExist(cb)) {
                        iv::ChangeBlipColour(cb, rp.isHost ? 5 : 3);
                        iv::ChangeBlipScale(cb, 0.85f);
                        iv::ChangeBlipNameFromAscii(cb, rp.username.c_str());
                        iv::SetBlipAsFriendly(cb, true);
                        iv::SetBlipAsShortRange(cb, false);
                        rp.coordBlip = cb;
                    }
                    rp.lastCoordBlipMs = nowMs;
                }

                if (rp.nextSpawnTryMs != 0 && static_cast<int32_t>(nowMs - rp.nextSpawnTryMs) < 0) {
                    continue;
                }

                if (rp.streamingModel != desiredModel) {
                    if (rp.streamingModel != 0) {
                        iv::MarkModelAsNoLongerNeeded(rp.streamingModel);
                    }
                    rp.streamingModel = desiredModel;
                    rp.streamStartMs  = nowMs;
                    iv::RequestModel(desiredModel);
                }
                if (!iv::HasModelLoaded(desiredModel)) {
                    if (nowMs >= rp.streamStartMs && (nowMs - rp.streamStartMs > 10000)) {
                        ++deepCounters_.modelTimeouts;
                        GCIV_LOG("WorldSync: Remote model 0x%08X timed out (10s) for id=%u '%s' -> falling back to lightweight ped",
                                 desiredModel, rp.playerId, rp.username.c_str());
                        telem::EmitEvent(net, lx, ly, lz, "REM_MODEL_TO id=%u m=%08X", rp.playerId, desiredModel);
                        iv::MarkModelAsNoLongerNeeded(desiredModel);
                        rp.streamingModel = 0;
                        rp.fallbackToMp   = true;
                        rp.nextSpawnTryMs = nowMs + 500;
                    }
                    continue;
                }
                iv::Ped ped = 0;
                iv::CreateChar(4, rp.streamingModel, rp.state.posX, rp.state.posY, rp.state.posZ, &ped, true);
                if (!iv::DoesCharExist(ped)) {
                    // Fallback: spawn in local loaded area then immediately move to target coords
                    iv::CreateChar(4, rp.streamingModel, lx + 1.5f, ly + 1.5f, lz + 0.5f, &ped, true);
                    if (iv::DoesCharExist(ped)) {
                        iv::SetCharCoordinatesNoOffset(ped, rp.state.posX, rp.state.posY, rp.state.posZ);
                    }
                }
                iv::MarkModelAsNoLongerNeeded(rp.streamingModel);
                rp.streamingModel = 0;
                if (!iv::DoesCharExist(ped)) {
                    ++deepCounters_.spawnFailures;
                    rp.nextSpawnTryMs = nowMs + 1500;
                    if (nowMs - rp.lastDiagLogMs >= 5000) {
                        rp.lastDiagLogMs = nowMs;
                        GCIV_LOG("WorldSync: CreateChar FAILED for id=%u '%s' model=0x%08X pos=(%.1f,%.1f,%.1f) dist=%.1f",
                                 rp.playerId, rp.username.c_str(), desiredModel,
                                 rp.state.posX, rp.state.posY, rp.state.posZ, distToState);
                        telem::EmitEvent(net, lx, ly, lz, "REM_SPAWN_FAIL id=%u m=%08X d=%.0f", rp.playerId, desiredModel, distToState);
                    }
                    continue;
                }

                if (iv::DoesBlipExist(rp.coordBlip)) {
                    iv::RemoveBlip(rp.coordBlip);
                    rp.coordBlip = 0;
                }
                GCIV_LOG("WorldSync: Spawned remote ped=%d for id=%u '%s' model=0x%08X pos=(%.1f,%.1f,%.1f) dist=%.1f",
                         ped, rp.playerId, rp.username.c_str(), desiredModel,
                         rp.state.posX, rp.state.posY, rp.state.posZ, distToState);

                iv::SetCharDefaultComponentVariation(ped);
                // When Mission Host is represented by M_Y_Multiplayer in base GTA IV (where ig_niko
                // isn't in peds.ide), style him with a Niko-inspired look (stubble face, dark jacket,
                // dark jeans, boots, fingerless gloves) instead of generic default components.
                if (rp.isHost && desiredModel == iv::Models::MultiplayerMale()) {
                    CharProfilePayload nikoLook{};
                    nikoLook.enabled = 1;
                    nikoLook.gender  = 0;
                    // Head=0 (Eastern European stubble), Upper=2 (dark jacket), Lower=1 (dark pants),
                    // Hands=1 (gloves), Feet=1 (boots), Hair=0 (buzzcut)
                    nikoLook.compDraw[0] = 0; nikoLook.compTex[0] = 0;
                    nikoLook.compDraw[1] = 2; nikoLook.compTex[1] = 0;
                    nikoLook.compDraw[2] = 1; nikoLook.compTex[2] = 0;
                    nikoLook.compDraw[4] = 1; nikoLook.compTex[4] = 0;
                    nikoLook.compDraw[5] = 1; nikoLook.compTex[5] = 0;
                    nikoLook.compDraw[7] = 0; nikoLook.compTex[7] = 0;
                    nikoLook.propDraw[0] = -1; nikoLook.propDraw[1] = -1; nikoLook.propDraw[2] = -1;
                    CharStudio::ApplyProfileToPed(ped, nikoLook);
                }
                iv::SetCharAsMissionChar(ped);
                iv::SetCharInvincible(ped, true);
                iv::SetCharProofs(ped, true, true, true, true, true);
                iv::SetBlockingOfNonTemporaryEvents(ped, true);
                iv::SetCharKeepTask(ped, true);
                iv::SetCharNeverTargetted(ped, true);
                iv::SetCharWillFlyThroughWindscreen(ped, false);
                iv::SetCharDropsWeaponsWhenDead(ped, false);
                iv::SetCharCantBeDraggedOut(ped, true);
                iv::SetCharRelationshipGroup(ped, 0);

                rp.ped               = ped;
                rp.spawnedModel      = desiredModel;
                rp.appliedProfileVer = 0;
                rp.lastWeapon        = 0;
                rp.lastCollisionRelaxed = false;
                rp.lastJumping       = false;

                iv::Blip b = 0;
                iv::AddBlipForChar(ped, &b);
                if (iv::DoesBlipExist(b)) {
                    iv::ChangeBlipColour(b, rp.isHost ? 5 : 3);
                    iv::ChangeBlipScale(b, 0.85f);
                    iv::ChangeBlipNameFromAscii(b, rp.username.c_str());
                    iv::SetBlipAsFriendly(b, true);
                    iv::SetBlipAsShortRange(b, false);
                    rp.blip = b;
                }
            }

            // Dirty-checked custom character variations
            if (useProfile && rp.appliedProfileVer != profVer) {
                CharStudio::ApplyProfileToPed(rp.ped, *prof);
                rp.appliedProfileVer = profVer;
            }

            // Weapon sync (GTA IV unarmed is 0 or 46/0x2E; valid weapons are 1..36 incl. EFLC)
            uint32_t desiredRemWep = (rp.state.weaponHash >= 1u && rp.state.weaponHash <= 36u) ? rp.state.weaponHash : 0u;
            if (desiredRemWep != rp.lastWeapon) {
                if (desiredRemWep == 0u) {
                    iv::SetCurrentCharWeapon(rp.ped, 0, true);
                } else {
                    if (!iv::HasCharGotWeapon(rp.ped, desiredRemWep)) {
                        iv::GiveWeaponToChar(rp.ped, desiredRemWep, 999, false);
                    }
                    iv::SetCurrentCharWeapon(rp.ped, desiredRemWep, true);
                }
                rp.lastWeapon = desiredRemWep;
            }

            // Vehicle vs on-foot sync
            bool seatedInSyncedVeh = false;
            if ((rp.state.flags & PF_IN_VEHICLE) != 0 && rp.state.vehNetId != 0) {
                iv::Vehicle v = GetLocalVehicleByNetId(rp.state.vehNetId, isHost);
                if (iv::DoesVehicleExist(v)) {
                    seatedInSyncedVeh = true;
                    if (!iv::IsCharInCar(rp.ped, v)) {
                        if (rp.state.seatIndex < 0) {
                            iv::WarpCharIntoCar(rp.ped, v);
                        } else {
                            iv::WarpCharIntoCarAsPassenger(rp.ped, v, static_cast<uint32_t>(rp.state.seatIndex));
                        }
                    }
                }
            }

            if (!seatedInSyncedVeh) {
                if (iv::IsCharInAnyCar(rp.ped)) {
                    iv::WarpCharFromCarToCoord(rp.ped, rp.state.posX, rp.state.posY, rp.state.posZ);
                }

                // Render-delayed interpolated pose from the snapshot ring
                ext::RemotePlayerPose target{};
                ext::RemotePlayerPose pa{}, pb{};
                float alpha = 0.0f, extrapSec = 0.0f;
                if (rp.poses.Sample(nowMs, pa, pb, alpha, extrapSec)) {
                    ext::BlendPlayerPose(pa, pb, alpha, extrapSec, target);
                } else {
                    target.posX    = rp.state.posX;
                    target.posY    = rp.state.posY;
                    target.posZ    = rp.state.posZ;
                    target.heading = rp.state.heading;
                }

                float cx = 0, cy = 0, cz = 0, ch = 0;
                iv::GetCharCoordinates(rp.ped, &cx, &cy, &cz);
                iv::GetCharHeading(rp.ped, &ch);
                float d = Math::Dist3D(cx, cy, cz, target.posX, target.posY, target.posZ);
                float dz = std::fabs(cz - target.posZ);
                float speed = std::sqrt(rp.state.velX * rp.state.velX + rp.state.velY * rp.state.velY);
                bool combatStance = (rp.state.flags & (PF_SHOOTING | PF_AIMING | PF_MELEE)) != 0;
                bool inAir = (rp.state.flags & PF_JUMPING) != 0;

                // Rising-edge jump trigger: replay the remote ped's takeoff once so its
                // animation matches the Host without spamming TaskJump every frame.
                if (inAir && !rp.lastJumping && !combatStance) {
                    iv::TaskJump(rp.ped, false);
                }
                rp.lastJumping = inAir;

                if (policy::ShouldTeleportSnap(cx - target.posX, cy - target.posY,
                                               cz - target.posZ, rp.poses.teleportSnapDist)) {
                    iv::SetCharCoordinatesNoOffset(rp.ped, target.posX, target.posY, target.posZ);
                    iv::SetCharHeading(rp.ped, target.heading);
                } else if (combatStance || inAir || d > 2.4f || dz > 0.85f) {
                    // Aiming/strafing, jumping/falling, stairs, or large drift: smooth kinematic track
                    float a = 1.0f - std::exp((inAir ? -22.0f : -12.0f) * dt);
                    iv::SetCharCoordinatesNoOffset(rp.ped,
                                                   Math::Lerp(cx, target.posX, a),
                                                   Math::Lerp(cy, target.posY, a),
                                                   Math::Lerp(cz, target.posZ, a));
                    iv::SetCharHeading(rp.ped, Math::LerpAngleDeg(ch, target.heading, a));
                } else if (speed <= 0.45f && d <= 0.40f) {
                    // Standing still: gently settle heading without breaking idle stance
                    float hd = target.heading - ch;
                    while (hd > 180.0f) hd -= 360.0f;
                    while (hd < -180.0f) hd += 360.0f;
                    if (std::fabs(hd) > 8.0f) {
                        float a = 1.0f - std::exp(-10.0f * dt);
                        iv::SetCharHeading(rp.ped, Math::LerpAngleDeg(ch, target.heading, a));
                    }
                } else if (speed <= 0.45f && d > 0.40f) {
                    // Gently close small stop-offset
                    float a = 1.0f - std::exp(-8.0f * dt);
                    iv::SetCharCoordinatesNoOffset(rp.ped,
                                                   Math::Lerp(cx, target.posX, a),
                                                   Math::Lerp(cy, target.posY, a),
                                                   Math::Lerp(cz, target.posZ, a));
                    iv::SetCharHeading(rp.ped, Math::LerpAngleDeg(ch, target.heading, a));
                }
                // Note: while walking/running/sprinting within 2.4m (normal on-foot movement),
                // let TaskGoStraightToCoord below drive natural GTA IV footwork animations!

                // Ducking & combat/locomotion tasks (throttled to avoid animation reset)
                bool wantDuck = (rp.state.flags & PF_DUCKING) != 0;
                if (iv::IsCharDucking(rp.ped) != wantDuck) {
                    iv::SetCharDucking(rp.ped, wantDuck);
                }

                if (nowMs - rp.lastTaskMs >= 200) {
                    rp.lastTaskMs = nowMs;
                    if ((rp.state.flags & PF_SHOOTING) != 0) {
                        iv::TaskShootAtCoord(rp.ped, rp.state.aimX, rp.state.aimY, rp.state.aimZ, 300, 3);
                    } else if ((rp.state.flags & PF_AIMING) != 0) {
                        iv::TaskAimGunAtCoord(rp.ped, rp.state.aimX, rp.state.aimY, rp.state.aimZ, 350);
                    } else if (!inAir && (speed > 0.45f || d > 0.40f)) {
                        uint32_t moveMode = (rp.state.flags & PF_ON_FOOT_SPRINT || speed > 5.0f) ? 4u
                                          : ((rp.state.flags & PF_ON_FOOT_RUN || speed > 2.4f) ? 3u : 2u);
                        iv::TaskGoStraightToCoord(rp.ped, target.posX + rp.state.velX * 0.35f,
                                                  target.posY + rp.state.velY * 0.35f,
                                                  target.posZ, moveMode, 600);
                    }
                }
            }

            // Floating player nametag (within 80m)
            float px = 0, py = 0, pz = 0;
            iv::GetCharCoordinates(rp.ped, &px, &py, &pz);
            float distToLocal = Math::Dist3D(lx, ly, lz, px, py, pz);

            // Close-range on-foot collision relax: stop remote peds shoving the
            // local player. Native call only on transitions; collision is always
            // restored when moving apart or when either player enters a vehicle.
            bool relaxCollision = policy::CollisionAndDamageGuard::ShouldRelaxRemotePlayerCollision(
                distToLocal, (rp.state.flags & PF_IN_VEHICLE) != 0, iv::IsCharInAnyCar(localPed));
            if (relaxCollision != rp.lastCollisionRelaxed) {
                iv::SetCharCollision(rp.ped, !relaxCollision);
                rp.lastCollisionRelaxed = relaxCollision;
            }

            if (!IsCutsceneActive() && distToLocal < 80.0f && distToLocal > 0.4f) {
                float sx = 0, sy = 0;
                if (iv::WorldToScreen(px, py, pz + 1.15f, sx, sy)) {
                    DrawFloatingNametag(sx, sy, rp.username, rp.isHost, distToLocal);
                }
            }
        }
    }

    void DrawFloatingNametag(float sx, float sy, const std::string& name, bool isHost, float dist) {
        std::string label = isHost ? ("[HOST] " + name) : name;
        float w = Math::Clamp(0.012f + static_cast<float>(label.size()) * 0.0056f, 0.06f, 0.22f);
        float h = 0.022f;
        uint8_t alpha = (dist > 55.0f) ? static_cast<uint8_t>(Math::Clamp((80.0f - dist) / 25.0f, 0.2f, 1.0f) * 210.0f) : 210;

        iv::DrawRect(sx, sy, w, h, 12, 14, 20, static_cast<uint32_t>(alpha * 0.78f));
        iv::SetTextFont(0);
        iv::SetTextScale(0.18f, 0.28f);
        iv::SetTextProportional(true);
        iv::SetTextCentre(true);
        iv::SetTextRightJustify(false);
        iv::SetTextWrap(0.0f, 1.0f);
        iv::SetTextDropshadow(true, 0, 0, 0, alpha);
        if (isHost) {
            iv::SetTextColour(250, 204, 21, alpha);
        } else {
            iv::SetTextColour(125, 211, 252, alpha);
        }
        iv::DisplayTextWithLiteralString(sx, sy - 0.009f, "STRING", label.c_str());
        iv::SetTextCentre(false);
    }

    // --- HOST TICK ---
    void TickHost(uint32_t nowMs, float dt, iv::Ped localPed, NetClient& net) {
        // 0. Drain captured mission script IPL / cutscene room / scene loads and relay to Partners
        float hlx = 0, hly = 0, hlz = 0;
        iv::GetCharCoordinates(localPed, &hlx, &hly, &hlz);
        ScriptEnvSync::Instance().TickHost(nowMs, net, hlx, hly, hlz);

        // 1. Update Partner-owned vehicles smoothly on Host (e.g. Partner driving Wingman car)
        UpdateSyncedVehiclesKinematics(nowMs, dt, localPed, net.GetLocalPlayerId(), true);

        // 2. Broadcast WorldState at 2 Hz
        if (nowMs - lastWorldSendMs_ >= 500) {
            lastWorldSendMs_ = nowMs;
            SendHostWorldState(nowMs, net);
        }

        // 3. Broadcast VehicleBatch at 20 Hz
        if (nowMs - lastVehSendMs_ >= 50) {
            lastVehSendMs_ = nowMs;
            SendHostVehicleBatch(nowMs, localPed, net);
        }

        // 4. Broadcast PedBatch at 15 Hz
        if (nowMs - lastPedSendMs_ >= 66) {
            lastPedSendMs_ = nowMs;
            SendHostPedBatch(nowMs, localPed, net);
        }

        // 5. Cutscene start / stop monitor (debounced so multi-part cutscenes never flicker stop/start)
        TickHostCutsceneMonitor(nowMs, localPed, net);

        // 6. Co-op +0.8x mission enemy scaling (spawns matching reinforcements when Partner is connected)
        if (nowMs - lastEnemyScaleMs_ >= 1500u) {
            lastEnemyScaleMs_ = nowMs;
            TickHostMissionEnemyScaling(localPed);
        }
    }

    void TickHostMissionEnemyScaling(iv::Ped localPed) {
        const bool inMission = iv::GetMissionFlag();
        if (!inMission || hostCutsceneActive_ || remotePlayers_.empty()) {
            if (!inMission) {
                hostScaledEnemies_.clear();
                hostReinforcementPeds_.clear();
            }
            return;
        }
        // Prune dead/deleted reinforcement handles
        for (auto it = hostReinforcementPeds_.begin(); it != hostReinforcementPeds_.end();) {
            if (!iv::DoesCharExist(*it) || iv::IsCharDead(*it)) it = hostReinforcementPeds_.erase(it);
            else ++it;
        }
        std::unordered_set<iv::Ped> skipPeds;
        skipPeds.insert(localPed);
        for (const auto& kv : remotePlayers_) {
            if (kv.second.ped != 0) skipPeds.insert(kv.second.ped);
        }
        for (iv::Ped rp : hostReinforcementPeds_) skipPeds.insert(rp);

        float hx = 0, hy = 0, hz = 0;
        iv::GetCharCoordinates(localPed, &hx, &hy, &hz);
        std::vector<iv::Ped> allPeds;
        iv::GetAllPedHandles(allPeds);
        if (allPeds.size() >= 70u) return;

        std::vector<iv::Ped> activeOrigEnemies;
        for (iv::Ped p : allPeds) {
            if (skipPeds.count(p) || iv::IsCharDead(p) || iv::IsCharInAnyCar(p)) continue;
            if (!iv::IsPedInCombat(p) && !iv::IsCharShooting(p)) continue;
            float px = 0, py = 0, pz = 0;
            iv::GetCharCoordinates(p, &px, &py, &pz);
            if (Math::Dist3D(hx, hy, hz, px, py, pz) > 85.0f) continue;
            hostScaledEnemies_.insert(p);
            activeOrigEnemies.push_back(p);
        }
        if (activeOrigEnemies.empty()) return;

        // +0.8x reinforcement scaling (1.8x total enemies, capped at +10 per mission encounter)
        size_t targetExtra = std::min<size_t>(10u, (hostScaledEnemies_.size() * 8u) / 10u);
        size_t spawnedThisTick = 0;
        while (hostReinforcementPeds_.size() < targetExtra && spawnedThisTick < 2u && allPeds.size() + spawnedThisTick < 72u) {
            iv::Ped src = activeOrigEnemies[hostReinforcementPeds_.size() % activeOrigEnemies.size()];
            uint32_t model = 0, wep = 0;
            iv::GetCharModel(src, &model);
            iv::GetCurrentCharWeapon(src, &wep);
            if (model == 0 || !iv::HasModelLoaded(model)) break;
            float sx = 0, sy = 0, sz = 0;
            iv::GetCharCoordinates(src, &sx, &sy, &sz);
            float ang = static_cast<float>(hostReinforcementPeds_.size() * 137 % 360) * 0.01745329f;
            iv::Ped clone = 0;
            iv::CreateChar(4, model, sx + std::cos(ang) * 2.2f, sy + std::sin(ang) * 2.2f, sz, &clone, true);
            if (!iv::DoesCharExist(clone)) break;
            iv::SetCharDefaultComponentVariation(clone);
            iv::SetCharHealth(clone, 200);
            if (wep != 0) {
                iv::GiveWeaponToChar(clone, wep, 250, false);
                iv::SetCurrentCharWeapon(clone, wep, true);
            }
            iv::SetCharRelationshipGroup(clone, 25); // RG_MISSION_ENEMY
            iv::SetCharRelationship(clone, 5, 0);    // HATE player
            iv::TaskCombat(clone, localPed);
            hostReinforcementPeds_.push_back(clone);
            ++spawnedThisTick;
        }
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
        if (hostCutsceneActive_ && !hostCutsceneName_.empty()) {
            hint = "Cutscene: " + hostCutsceneName_;
        }
        std::strncpy(ws.missionHint, hint.c_str(), sizeof(ws.missionHint) - 1);

        // Collect active mission/objective blips (exclude our own remote player blips)
        std::unordered_set<iv::Blip> ownBlips;
        for (const auto& kv : remotePlayers_) {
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

    void SendHostVehicleBatch(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
        // Prune dead/deleted handles from Host maps
        for (auto it = hostVehHandleToNet_.begin(); it != hostVehHandleToNet_.end();) {
            if (!iv::DoesVehicleExist(it->first)) {
                hostVehNetToHandle_.erase(it->second);
                hostVehOwners_.erase(it->second);
                hostWingmanNets_.erase(it->second);
                hostVehKinPrev_.erase(it->first);
                it = hostVehHandleToNet_.erase(it);
            } else {
                ++it;
            }
        }

        float hx = 0, hy = 0, hz = 0;
        iv::GetCharCoordinates(localPed, &hx, &hy, &hz);
        iv::Vehicle hostVeh = 0;
        if (iv::IsCharInAnyCar(localPed)) {
            iv::StoreCarCharIsInNoSave(localPed, &hostVeh);
        }

        // Priority anchors: Host + every connected remote player
        std::vector<policy::EntityPriorityRanker::PlayerAnchor> anchors;
        CollectPlayerAnchors(anchors);
        anchors.push_back({ hx, hy, hz });

        iv::GetAllVehicleHandles(tmpVehs_);
        struct Cand {
            iv::Vehicle veh;
            float       score;
            bool        isMission;
            bool        isWingman;
            uint32_t    netId;
        };
        std::vector<Cand> cands;
        cands.reserve(tmpVehs_.size());

        for (iv::Vehicle v : tmpVehs_) {
            float vx = 0, vy = 0, vz = 0;
            iv::GetCarCoordinates(v, &vx, &vy, &vz);
            float dHost = Math::Dist3D(hx, hy, hz, vx, vy, vz);
            uint32_t existingNet = 0;
            auto it = hostVehHandleToNet_.find(v);
            if (it != hostVehHandleToNet_.end()) existingNet = it->second;

            bool isWing = (existingNet != 0 && hostWingmanNets_.count(existingNet) > 0);
            bool isMiss = iv::IsCarAMissionCar(v);
            if (v != hostVeh && !isWing && !isMiss && dHost > 160.0f) continue;

            iv::Ped drv = 0;
            iv::GetDriverOfCar(v, &drv);
            uint32_t numPass = 0;
            iv::GetNumberOfPassengers(v, &numPass);
            bool occupied = iv::DoesCharExist(drv) || numPass > 0;

            float minDist = policy::EntityPriorityRanker::MinDistToPlayers(
                vx, vy, vz, anchors.data(), anchors.size());
            float score = policy::EntityPriorityRanker::ScoreVehicle(
                minDist, v == hostVeh, isWing, isMiss, occupied);
            cands.push_back({ v, score, isMiss, isWing, existingNet });
        }

        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score < b.score; });

        uint32_t curH = 12, curM = 0;
        iv::GetTimeOfDay(&curH, &curM);
        bool isNight = (curH >= 20 || curH < 6);

        auto SendVehicleBatch = [&](size_t begin, uint8_t fullSnapshot) {
            VehicleBatchPayload batch{};
            batch.timestampMs    = nowMs;
            batch.isFullSnapshot = fullSnapshot;

            uint8_t outCount = 0;
            for (size_t i = begin; i < cands.size() && outCount < MAX_VEHICLES_PER_BATCH; ++i) {
                const auto& c = cands[i];
                uint32_t netId = AllocateHostVehNetId(c.veh);
                uint32_t owner = 0;
                auto oit = hostVehOwners_.find(netId);
                if (oit != hostVehOwners_.end()) owner = oit->second;

                // If Host is driving it, Host owns it
                iv::Ped drv = 0;
                iv::GetDriverOfCar(c.veh, &drv);
                if (drv == localPed) {
                    owner = net.GetLocalPlayerId();
                }

                SyncedVehicleData& dst = batch.vehicles[outCount++];
                PackVehicleData(c.veh, netId, owner, c.isMission, c.isWingman, isNight, nowMs, dst);
            }

            batch.count = outCount;
            net.SendUnreliable(MsgType::VehicleBatch, batch);
        };

        // Batch 0: top candidates as the authoritative full snapshot.
        SendVehicleBatch(0, 1);
        // Batch 1: cap overflow to 8 extra cars (24 total max) so Partner never blows streaming pools.
        if (cands.size() > MAX_VEHICLES_PER_BATCH) {
            if (cands.size() > MAX_VEHICLES_PER_BATCH + 8) {
                cands.resize(MAX_VEHICLES_PER_BATCH + 8);
            }
            SendVehicleBatch(MAX_VEHICLES_PER_BATCH, 0);
        }
    }

    void PackVehicleData(iv::Vehicle v, uint32_t netId, uint32_t ownerId,
                         bool isMission, bool isWingman, bool isNight, uint32_t nowMs,
                         SyncedVehicleData& dst) {
        std::memset(&dst, 0, sizeof(dst));
        dst.netId         = netId;
        dst.ownerPlayerId = ownerId;
        iv::GetCarModel(v, &dst.modelHash);
        iv::GetCarCoordinates(v, &dst.posX, &dst.posY, &dst.posZ);

        Vec3Native vel{};
        iv::GetCarSpeedVector(v, &vel, false);
        dst.velX = vel.x;
        dst.velY = vel.y;
        dst.velZ = vel.z;

        // Cosmetic steering/brake cues derived from motion history (zero wire change).
        float curHeading = 0.0f;
        iv::GetCarHeading(v, &curHeading);
        float speedMps = std::sqrt(vel.x * vel.x + vel.y * vel.y);
        HostVehKinPrev& prev = hostVehKinPrev_[v];
        float dtSec = (prev.lastMs != 0)
                        ? static_cast<float>(static_cast<int32_t>(nowMs - prev.lastMs)) * 0.001f
                        : 0.0f;
        float yawRate = 0.0f;
        if (dtSec > 0.01f) {
            float dh = curHeading - prev.lastHeading;
            while (dh > 180.0f) dh -= 360.0f;
            while (dh < -180.0f) dh += 360.0f;
            yawRate = dh / dtSec;
        }
        dst.steerAngle = policy::VehicleVisualPolicy::EstimateSteerBias(yawRate, speedMps);

        iv::GetVehicleQuaternion(v, &dst.qx, &dst.qy, &dst.qz, &dst.qw);
        Math::QuatNormalize(dst.qx, dst.qy, dst.qz, dst.qw);

        int32_t c1 = 0, c2 = 0, c3 = 0, c4 = 0;
        iv::GetCarColours(v, &c1, &c2);
        iv::GetExtraCarColours(v, &c3, &c4);
        dst.color1 = static_cast<uint8_t>(c1 & 0xFF);
        dst.color2 = static_cast<uint8_t>(c2 & 0xFF);
        dst.color3 = static_cast<uint8_t>(c3 & 0xFF);
        dst.color4 = static_cast<uint8_t>(c4 & 0xFF);

        uint32_t maxP = 0;
        iv::GetMaximumNumberOfPassengers(v, &maxP);
        dst.seatCount    = static_cast<int8_t>(std::min<uint32_t>(maxP + 1, 16));
        dst.engineHealth = iv::GetEngineHealth(v);

        // Pack 4 burst tyres (FL/FR/RL/RR) + 4 broken/damaged doors into reserved byte (zero protocol break)
        uint8_t tyreBits = 0;
        uint8_t doorBits = 0;
        for (int i = 0; i < 4; ++i) {
            if (iv::IsCarTyreBurst(v, policy::VehicleDamageMask::kWheelIndices[i])) {
                tyreBits |= static_cast<uint8_t>(1u << i);
            }
            if (iv::IsCarDoorDamaged(v, i)) {
                doorBits |= static_cast<uint8_t>(1u << i);
            }
        }
        dst.reserved = policy::VehicleDamageMask::Pack(tyreBits, doorBits);

        uint16_t flags = VF_NONE;
        iv::Ped drv = 0;
        iv::GetDriverOfCar(v, &drv);
        bool hasDriver = iv::DoesCharExist(drv);
        float speed = std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);

        if (hasDriver || speed > 0.5f) flags |= VF_ENGINE_ON;
        if (isNight && (hasDriver || speed > 0.5f)) flags |= VF_LIGHTS_ON;
        if (iv::IsCarSirenOn(v)) flags |= VF_SIREN_ON;
        uint32_t lockStatus = 0;
        iv::GetCarDoorLockStatus(v, &lockStatus);
        if (lockStatus >= 2) flags |= VF_DOORS_LOCKED;
        if (isMission) flags |= VF_MISSION_CAR;
        if (isWingman) flags |= VF_WINGMAN_CAR;
        if (iv::IsCarDead(v)) flags |= VF_DEAD;
        if (iv::IsCarOnFire(v)) flags |= VF_ON_FIRE;
        if (policy::VehicleVisualPolicy::ShouldShowBrakeLights(prev.lastSpeed, speedMps, dtSec, hasDriver)) {
            flags |= VF_BRAKELIGHTS;
        }
        dst.flags = flags;

        prev.lastHeading = curHeading;
        prev.lastSpeed   = speedMps;
        prev.lastMs      = nowMs;
    }

    void SendHostPedBatch(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
        for (auto it = hostPedHandleToNet_.begin(); it != hostPedHandleToNet_.end();) {
            if (!iv::DoesCharExist(it->first)) {
                hostPedNetToHandle_.erase(it->second);
                it = hostPedHandleToNet_.erase(it);
            } else {
                ++it;
            }
        }

        std::unordered_set<iv::Ped> skipPeds;
        skipPeds.insert(localPed);
        for (const auto& kv : remotePlayers_) {
            if (kv.second.ped != 0) skipPeds.insert(kv.second.ped);
        }

        float hx = 0, hy = 0, hz = 0;
        iv::GetCharCoordinates(localPed, &hx, &hy, &hz);

        // Priority anchors: Host + every connected remote player
        std::vector<policy::EntityPriorityRanker::PlayerAnchor> anchors;
        CollectPlayerAnchors(anchors);
        anchors.push_back({ hx, hy, hz });

        iv::GetAllPedHandles(tmpPeds_);
        struct Cand {
            iv::Ped ped;
            float   score;
            bool    inCombat;
            bool    shooting;
            uint32_t vehNet;
            int8_t  seat;
        };
        std::vector<Cand> cands;
        cands.reserve(tmpPeds_.size());

        for (iv::Ped p : tmpPeds_) {
            if (skipPeds.count(p)) continue;
            float px = 0, py = 0, pz = 0;
            iv::GetCharCoordinates(p, &px, &py, &pz);
            float dHost = Math::Dist3D(hx, hy, hz, px, py, pz);
            if (dHost > 95.0f) continue;

            bool combat   = iv::IsPedInCombat(p);
            bool shooting = iv::IsCharShooting(p);
            bool dead     = iv::IsCharDead(p);
            uint32_t wep  = 0;
            iv::GetCurrentCharWeapon(p, &wep);

            uint32_t vehNet = 0;
            int8_t seat = -1;
            if (iv::IsCharInAnyCar(p)) {
                iv::Vehicle v = 0;
                iv::StoreCarCharIsInNoSave(p, &v);
                auto vit = hostVehHandleToNet_.find(v);
                if (vit != hostVehHandleToNet_.end()) {
                    vehNet = vit->second;
                    iv::Ped drv = 0;
                    iv::GetDriverOfCar(v, &drv);
                    if (drv != p) {
                        uint32_t maxP = 0;
                        iv::GetMaximumNumberOfPassengers(v, &maxP);
                        for (uint32_t s = 0; s < std::min<uint32_t>(maxP, 8); ++s) {
                            iv::Ped occ = 0;
                            iv::GetCharInCarPassengerSeat(v, s, &occ);
                            if (occ == p) { seat = static_cast<int8_t>(s); break; }
                        }
                    }
                }
            }

            // Skip uninteresting dead ambient peds unless already tracked
            if (dead && hostPedHandleToNet_.find(p) == hostPedHandleToNet_.end()) continue;

            float minDist = policy::EntityPriorityRanker::MinDistToPlayers(
                px, py, pz, anchors.data(), anchors.size());
            float score = policy::EntityPriorityRanker::ScorePed(
                minDist, combat, shooting, wep != 0, vehNet != 0);
            cands.push_back({ p, score, combat, shooting, vehNet, seat });
        }

        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score < b.score; });

        auto SendPedBatch = [&](size_t begin, uint8_t fullSnapshot) {
            PedBatchPayload batch{};
            batch.timestampMs    = nowMs;
            batch.isFullSnapshot = fullSnapshot;

            uint8_t outCount = 0;
            for (size_t i = begin; i < cands.size() && outCount < MAX_PEDS_PER_BATCH; ++i) {
                const auto& c = cands[i];
                SyncedPedData& dst = batch.peds[outCount++];
                std::memset(&dst, 0, sizeof(dst));
                dst.netId = AllocateHostPedNetId(c.ped);
                iv::GetCharModel(c.ped, &dst.modelHash);
                iv::GetCurrentCharWeapon(c.ped, &dst.weaponHash);
                uint32_t hp = 200;
                iv::GetCharHealth(c.ped, &hp);
                dst.health = static_cast<int16_t>(std::min<uint32_t>(hp, 30000));
                iv::GetCharCoordinates(c.ped, &dst.posX, &dst.posY, &dst.posZ);
                iv::GetCharVelocity(c.ped, &dst.velX, &dst.velY, &dst.velZ);
                iv::GetCharHeading(c.ped, &dst.heading);
                iv::GetOffsetFromCharInWorldCoords(c.ped, 0.0f, 20.0f, 0.4f, &dst.aimX, &dst.aimY, &dst.aimZ);
                dst.vehNetId  = c.vehNet;
                dst.seatIndex = c.seat;

                uint16_t f = NPF_NONE;
                if (iv::IsCharDead(c.ped)) f |= NPF_DEAD;
                if (c.inCombat)            f |= NPF_IN_COMBAT | NPF_HOSTILE;
                if (c.shooting)            f |= NPF_SHOOTING;
                if (c.vehNet != 0)         f |= NPF_IN_VEHICLE;
                dst.flags = f;
            }
            batch.count = outCount;
            net.SendUnreliable(MsgType::PedBatch, batch);
        };

        // Send top 20 high-priority peds + small overflow batch (up to 12 more) so nearby
        // pedestrians on busy sidewalks don't flicker in/out of the top-20 window.
        SendPedBatch(0, 1);
        if (cands.size() > MAX_PEDS_PER_BATCH) {
            SendPedBatch(MAX_PEDS_PER_BATCH, 0);
        }
    }

    void TickHostCutsceneMonitor(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
        std::string curName = IVHooks::Instance().GetCurrentCutsceneName();
        bool loaded = iv::HasCutsceneLoaded();
        bool finished = iv::HasCutsceneFinished();
        bool activeNow = !curName.empty() && loaded && !finished;

        if (activeNow) {
            hostCutsceneEndPendingMs_ = 0;
            auto FillCutsceneCamOrPedPos = [&](CutsceneEventPayload& ce) {
                float cx = 0, cy = 0, cz = 0;
                uint32_t cam = 0;
                iv::GetRootCam(&cam);
                if (cam != 0) {
                    iv::GetCamPos(cam, &cx, &cy, &cz);
                }
                if (std::fabs(cx) > 0.5f || std::fabs(cy) > 0.5f || std::fabs(cz) > 0.5f) {
                    ce.posX = cx; ce.posY = cy; ce.posZ = cz;
                } else {
                    iv::GetCharCoordinates(localPed, &ce.posX, &ce.posY, &ce.posZ);
                }
            };
            if (!hostCutsceneActive_) {
                hostCutsceneActive_ = true;
                hostCutsceneName_   = curName;
                ScriptEnvSync::Instance().ReplayToPartners(net, 0);
                CutsceneEventPayload ce{};
                ce.active = 1;
                std::strncpy(ce.cutsceneName, curName.c_str(), sizeof(ce.cutsceneName) - 1);
                FillCutsceneCamOrPedPos(ce);
                net.SendReliable(MsgType::CutsceneEvent, ce);
                GCIV_LOG("WorldSync: Host cutscene started '%s' at cam=(%.1f,%.1f,%.1f)",
                         curName.c_str(), ce.posX, ce.posY, ce.posZ);
                uint32_t camIntr = 0;
                iv::GetInteriorAtCoords(ce.posX, ce.posY, ce.posZ, &camIntr);
                telem::EmitEvent(net, ce.posX, ce.posY, ce.posZ, "CUT_START %s in=%u", curName.c_str(), camIntr);
            } else if (curName != hostCutsceneName_) {
                // Transitioned directly to a new cutscene name
                hostCutsceneName_ = curName;
                CutsceneEventPayload ce{};
                ce.active = 1;
                std::strncpy(ce.cutsceneName, curName.c_str(), sizeof(ce.cutsceneName) - 1);
                FillCutsceneCamOrPedPos(ce);
                net.SendReliable(MsgType::CutsceneEvent, ce);
                GCIV_LOG("WorldSync: Host cutscene switched to '%s' at cam=(%.1f,%.1f,%.1f)",
                         curName.c_str(), ce.posX, ce.posY, ce.posZ);
            }
        } else if (hostCutsceneActive_) {
            // Debounce 1500ms: multi-part GTA IV cutscenes briefly report finished between scenes
            if (hostCutsceneEndPendingMs_ == 0) {
                hostCutsceneEndPendingMs_ = nowMs;
                return;
            }
            if (nowMs - hostCutsceneEndPendingMs_ < 1500) {
                return;
            }
            hostCutsceneEndPendingMs_ = 0;
            hostCutsceneActive_ = false;
            CutsceneEventPayload ce{};
            ce.active        = 0;
            ce.freeSeatIndex = -2;
            std::strncpy(ce.cutsceneName, hostCutsceneName_.c_str(), sizeof(ce.cutsceneName) - 1);
            iv::GetCharCoordinates(localPed, &ce.posX, &ce.posY, &ce.posZ);

            if (iv::IsCharInAnyCar(localPed)) {
                iv::Vehicle v = 0;
                iv::StoreCarCharIsInNoSave(localPed, &v);
                if (iv::DoesVehicleExist(v)) {
                    ce.hostInVehicle = 1;
                    ce.hostVehNetId  = AllocateHostVehNetId(v);
                    uint32_t maxP = 0;
                    iv::GetMaximumNumberOfPassengers(v, &maxP);
                    for (uint32_t s = 0; s < std::min<uint32_t>(maxP, 8); ++s) {
                        if (iv::IsCarPassengerSeatFree(v, s)) {
                            ce.freeSeatIndex = static_cast<int8_t>(s);
                            break;
                        }
                    }
                }
            }
            net.SendReliable(MsgType::CutsceneEvent, ce);
            GCIV_LOG("WorldSync: Host cutscene ended '%s'", hostCutsceneName_.c_str());
            hostCutsceneName_.clear();
        }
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
        if (partnerCutsceneStage_ != 0) {
            TickPartnerCutscene(nowMs, localPed, net, studio);
            if (partnerCutsceneStage_ >= 2 && partnerCutsceneStage_ <= 7) {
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
                PruneUnsyncedAmbientWorld(localPed);
            }
        }

        // 2. Smooth synced vehicle update + Partner-driven vehicle upstream sync
        UpdateSyncedVehiclesKinematics(nowMs, dt, localPed, net.GetLocalPlayerId(), false);
        if (nowMs - lastPartnerVehSendMs_ >= 50) {
            lastPartnerVehSendMs_ = nowMs;
            SendPartnerDrivenVehicle(nowMs, localPed, net);
        }

        // 3. Synced mission/combat peds + Partner combat damage detection
        UpdatePartnerSyncedPeds(nowMs, dt, localPed, net);

        // 4. Detect Partner damage dealt to synced vehicles
        CheckPartnerVehicleDamage(localPed, net);

        // 5. Prevent Partner from dying & breaking mission flow (GTA V-style instant co-op revive)
        TickPartnerDeathGuard(nowMs, localPed);

        // 5b. Non-blocking Partner scripted mission object streaming/spawning
        {
            float plx = 0, ply = 0, plz = 0;
            iv::GetCharCoordinates(localPed, &plx, &ply, &plz);
            ScriptEnvSync::Instance().TickPartner(nowMs, plx, ply, plz, partnerInCutscene_);
        }

        // 6. Partner cutscene standby is managed by OnCutsceneEvent (crash-safe)
    }

    void TickPartnerDeathGuard(uint32_t nowMs, iv::Ped localPed) {
        if (partnerReviveShieldActive_ && static_cast<int32_t>(nowMs - partnerReviveShieldUntilMs_) >= 0) {
            partnerReviveShieldActive_ = false;
            if (!partnerInCutscene_ && !fadeRegroup_.active) {
                iv::SetCharInvincible(localPed, false);
            }
        }
        if (partnerInCutscene_ || fadeRegroup_.active || !iv::DoesCharExist(localPed) || iv::IsCharDead(localPed)) {
            return;
        }
        uint32_t hp = 200;
        iv::GetCharHealth(localPed, &hp);
        // GTA IV ped health: 200 = 100%, <=100 = dead. Intercept just before death!
        if (hp > 0u && hp <= 112u && (lastPartnerReviveMs_ == 0 || (nowMs - lastPartnerReviveMs_) >= 5000u)) {
            lastPartnerReviveMs_       = nowMs;
            partnerReviveShieldUntilMs_ = nowMs + 4500u;
            partnerReviveShieldActive_  = true;
            iv::SetCharHealth(localPed, 175);
            iv::SetCharInvincible(localPed, true);
            Notify("Downed! Co-op auto-revived (4.5s shield)");
            const RemotePlayer* host = GetHostRemotePlayer();
            if (host && host->hasState && !iv::IsCharInAnyCar(localPed)) {
                float lx = 0, ly = 0, lz = 0;
                iv::GetCharCoordinates(localPed, &lx, &ly, &lz);
                if (Math::Dist3D(lx, ly, lz, host->state.posX, host->state.posY, host->state.posZ) > 45.0f) {
                    BeginFadeRegroup(host->state.posX, host->state.posY, host->state.posZ, 0, -2, nowMs);
                }
            }
        }
    }

    void PruneUnsyncedAmbientWorld(iv::Ped localPed) {
        IVHooks::Instance().SetTickPhase("world.PruneSetup");
        std::unordered_set<iv::Vehicle> keepVehs;
        std::unordered_set<iv::Ped>     keepPeds;

        keepPeds.insert(localPed);
        for (const auto& kv : remotePlayers_) {
            if (kv.second.ped != 0) keepPeds.insert(kv.second.ped);
        }
        for (const auto& kv : partnerPeds_) {
            if (kv.second.handle != 0) keepPeds.insert(kv.second.handle);
        }

        if (iv::IsCharInAnyCar(localPed)) {
            iv::Vehicle v = 0;
            iv::StoreCarCharIsInNoSave(localPed, &v);
            if (v != 0) keepVehs.insert(v);
        }
        iv::Vehicle lastCar = 0;
        iv::GetPlayersLastCarNoSave(&lastCar);
        if (lastCar != 0) keepVehs.insert(lastCar);

        for (const auto& kv : partnerVehicles_) {
            if (kv.second.handle != 0) keepVehs.insert(kv.second.handle);
        }

        // Prune ONLY pure ambient population peds on foot (never touch peds inside vehicles
        // or script/mission peds — warping seated peds out to delete them can crash GTA IV).
        IVHooks::Instance().SetTickPhase("world.PrunePeds");
        float plx = 0, ply = 0, plz = 0;
        iv::GetCharCoordinates(localPed, &plx, &ply, &plz);
        iv::GetAllPedHandles(tmpPeds_);
        int removedPeds = 0;
        for (iv::Ped p : tmpPeds_) {
            if (removedPeds >= 4) break;
            if (keepPeds.count(p)) continue;
            if (!IVHooks::Instance().IsPedAmbient(p)) continue;
            if (iv::IsCharInAnyCar(p)) continue;
            iv::Ped copy = p;
            iv::DeleteChar(&copy);
            ++removedPeds;
        }

        // Prune un-synced unoccupied ambient cars > 14m away (protecting mission/synced/occupied cars)
        IVHooks::Instance().SetTickPhase("world.PruneVehs");
        iv::GetAllVehicleHandles(tmpVehs_);
        int removedVehs = 0;
        for (iv::Vehicle v : tmpVehs_) {
            if (removedVehs >= 3) break;
            if (keepVehs.count(v)) continue;
            if (iv::IsCarAMissionCar(v)) continue;
            float vx = 0, vy = 0, vz = 0;
            iv::GetCarCoordinates(v, &vx, &vy, &vz);
            if (Math::Dist3D(plx, ply, plz, vx, vy, vz) < 14.0f) continue;
            iv::Ped drv = 0;
            iv::GetDriverOfCar(v, &drv);
            uint32_t numPass = 0;
            iv::GetNumberOfPassengers(v, &numPass);
            if (iv::DoesCharExist(drv) || numPass > 0) continue;
            iv::Vehicle copy = v;
            iv::DeleteCar(&copy);
            ++removedVehs;
        }
        IVHooks::Instance().SetTickPhase("world.Tick");
    }

    void UpdateSyncedVehiclesKinematics(uint32_t nowMs, float dt, iv::Ped localPed, uint32_t localId, bool isHost) {
        iv::Vehicle localVeh = 0;
        if (iv::IsCharInAnyCar(localPed)) {
            iv::StoreCarCharIsInNoSave(localPed, &localVeh);
        }
        float lx = 0, ly = 0, lz = 0;
        iv::GetCharCoordinates(localPed, &lx, &ly, &lz);

        size_t activeSpawnedVehs = 0;
        for (const auto& kv : partnerVehicles_) {
            if (iv::DoesVehicleExist(kv.second.handle)) ++activeSpawnedVehs;
        }
        static constexpr size_t kMaxPartnerSpawnedVehs = 24;

        // Only expire stale vehicles while Host is actively streaming batches; if Host opens
        // the Pause Menu / Map, keep existing synced vehicles alive instead of despawning them.
        const bool hostStreamingVehs = isHost || (lastAnyVehBatchRecvMs_ != 0 && (nowMs - lastAnyVehBatchRecvMs_) < 1500);

        for (auto it = partnerVehicles_.begin(); it != partnerVehicles_.end();) {
            SyncedVehicleEntry& e = it->second;
            float distToLocal = Math::Dist3D(lx, ly, lz, e.data.posX, e.data.posY, e.data.posZ);
            bool isImportantVeh = ((e.data.flags & (VF_MISSION_CAR | VF_WINGMAN_CAR)) != 0) || (e.data.ownerPlayerId != 0);
            float maxSpawnDist = isImportantVeh ? 220.0f : 140.0f;
            uint32_t expiryMs = isImportantVeh ? 3000u : 1800u;

            // Garbage-collect stale or far-away synced vehicles (never delete the car the local player is in)
            bool staleExpired = hostStreamingVehs && (nowMs - e.lastRecvMs > expiryMs);
            if ((staleExpired || (!isHost && distToLocal > maxSpawnDist + 40.0f)) && e.handle != localVeh) {
                if (e.streamingModel != 0) {
                    iv::MarkModelAsNoLongerNeeded(e.streamingModel);
                    e.streamingModel = 0;
                }
                bool isPartnerOrigin = (e.netId & 0x80000000u) != 0;
                if ((!isHost || isPartnerOrigin) && iv::DoesVehicleExist(e.handle)) {
                    if (isHost) {
                        hostVehHandleToNet_.erase(e.handle);
                        hostVehNetToHandle_.erase(e.netId);
                        hostVehOwners_.erase(e.netId);
                    }
                    iv::Vehicle copy = e.handle;
                    iv::DeleteCar(&copy);
                    if (activeSpawnedVehs > 0) --activeSpawnedVehs;
                }
                it = partnerVehicles_.erase(it);
                continue;
            }

            // Spawn vehicle non-blockingly if missing (gated by distance, pool cap & 32-bit virtual RAM;
            // never block Partner's own Wingman car or Host's current car).
            if (!iv::DoesVehicleExist(e.handle)) {
                bool isMyWingman = (e.data.ownerPlayerId == localId);
                if (!isHost && !isMyWingman && (distToLocal > maxSpawnDist ||
                                (!isImportantVeh && (activeSpawnedVehs >= kMaxPartnerSpawnedVehs || telem::GetAvailVirtualMB() < 450u)))) {
                    ++it;
                    continue;
                }
                if (e.nextSpawnTryMs != 0 && static_cast<int32_t>(nowMs - e.nextSpawnTryMs) < 0) {
                    ++it;
                    continue;
                }
                uint32_t model = e.data.modelHash;
                if (model == 0 || !iv::IsModelInCdimage(model) || !iv::IsThisModelAVehicle(model)) {
                    model = iv::Models::DefaultFallbackCar();
                }
                if (e.streamingModel != model) {
                    if (e.streamingModel != 0) {
                        iv::MarkModelAsNoLongerNeeded(e.streamingModel);
                    }
                    e.streamingModel = model;
                    e.streamStartMs  = nowMs;
                    iv::RequestModel(model);
                }
                if (!iv::HasModelLoaded(model)) {
                    if (nowMs >= e.streamStartMs && (nowMs - e.streamStartMs > 4000)) {
                        ++deepCounters_.modelTimeouts;
                        iv::MarkModelAsNoLongerNeeded(model);
                        e.streamingModel = 0;
                        e.nextSpawnTryMs = nowMs + 1500;
                    }
                    ++it;
                    continue;
                }
                iv::Vehicle v = 0;
                iv::CreateCar(model, e.data.posX, e.data.posY, e.data.posZ, &v, true);
                iv::MarkModelAsNoLongerNeeded(model);
                e.streamingModel = 0;
                if (!iv::DoesVehicleExist(v)) {
                    ++deepCounters_.spawnFailures;
                    e.nextSpawnTryMs = nowMs + 1500;
                    ++it;
                    continue;
                }
                ++activeSpawnedVehs;
                iv::SetCarAsMissionCar(v);
                iv::SetVehicleQuaternion(v, e.data.qx, e.data.qy, e.data.qz, e.data.qw);
                iv::ChangeCarColour(v, e.data.color1, e.data.color2);
                iv::SetExtraCarColours(v, e.data.color3, e.data.color4);
                e.handle = v;
                e.lastC1 = e.data.color1; e.lastC2 = e.data.color2;
                e.lastC3 = e.data.color3; e.lastC4 = e.data.color4;
                uint32_t hp = 1000;
                iv::GetCarHealth(v, &hp);
                e.lastKnownHealth = hp;
                if (isHost) {
                    hostVehHandleToNet_[v]     = e.netId;
                    hostVehNetToHandle_[e.netId] = v;
                }
            }

            // Check if local player is driving this synced vehicle -> DO NOT overwrite local driver's physics!
            iv::Ped drv = 0;
            iv::GetDriverOfCar(e.handle, &drv);
            bool localIsDriver = (drv == localPed);
            if (localIsDriver || (!isHost && e.data.ownerPlayerId == localId && e.handle == localVeh)) {
                ++it;
                continue;
            }

            // Render-delayed interpolated pose from the snapshot ring
            // (linear position + quaternion slerp + bounded extrapolation)
            ext::VehiclePose target{};
            ext::VehiclePose pa{}, pb{};
            float alpha = 0.0f, extrapSec = 0.0f;
            if (e.poses.Sample(nowMs, pa, pb, alpha, extrapSec)) {
                ext::BlendVehiclePose(pa, pb, alpha, extrapSec, target);
            } else {
                target.posX = e.data.posX;
                target.posY = e.data.posY;
                target.posZ = e.data.posZ;
                target.velX = e.data.velX;
                target.velY = e.data.velY;
                target.velZ = e.data.velZ;
                target.qx = e.data.qx;
                target.qy = e.data.qy;
                target.qz = e.data.qz;
                target.qw = e.data.qw;
            }

            float speed = std::sqrt(target.velX * target.velX + target.velY * target.velY + target.velZ * target.velZ);
            float horizSpeed = std::sqrt(target.velX * target.velX + target.velY * target.velY);

            float cx = 0, cy = 0, cz = 0;
            iv::GetCarCoordinates(e.handle, &cx, &cy, &cz);
            float dist = Math::Dist3D(cx, cy, cz, target.posX, target.posY, target.posZ);

            float cqx = 0, cqy = 0, cqz = 0, cqw = 1.0f;
            iv::GetVehicleQuaternion(e.handle, &cqx, &cqy, &cqz, &cqw);
            float tqx = target.qx, tqy = target.qy, tqz = target.qz, tqw = target.qw;
            Math::QuatNormalize(tqx, tqy, tqz, tqw);

            if (policy::ShouldTeleportSnap(cx - target.posX, cy - target.posY,
                                           cz - target.posZ, e.poses.teleportSnapDist)) {
                iv::SetCarCoordinatesNoOffset(e.handle, target.posX, target.posY, target.posZ);
                iv::SetVehicleQuaternion(e.handle, tqx, tqy, tqz, tqw);
                iv::SetCarForwardSpeed(e.handle, (speed >= 0.35f) ? Math::Clamp(horizSpeed, 0.0f, 55.0f) : 0.0f);
            } else if (speed < 0.35f) {
                // Stopped vehicle: gentle exponential settle + zero velocity impulse
                float a = 1.0f - std::exp(-10.0f * dt);
                if (dist > 0.03f) {
                    iv::SetCarCoordinatesNoOffset(e.handle,
                                                  Math::Lerp(cx, target.posX, a),
                                                  Math::Lerp(cy, target.posY, a),
                                                  Math::Lerp(cz, target.posZ, a));
                }
                float nqx, nqy, nqz, nqw;
                Math::QuatSlerp(cqx, cqy, cqz, cqw, tqx, tqy, tqz, tqw, a, nqx, nqy, nqz, nqw);
                iv::SetVehicleQuaternion(e.handle, nqx, nqy, nqz, nqw);
                float curSpd = 0.0f;
                iv::GetCarSpeed(e.handle, &curSpd);
                if (curSpd > 0.25f) {
                    iv::SetCarForwardSpeed(e.handle, 0.0f);
                }
            } else {
                // Moving vehicle: smooth position lerp + Z-clamp + quaternion slerp + wheel-aligned forward speed
                float aPos = 1.0f - std::exp(-16.0f * dt);
                float aRot = 1.0f - std::exp(-14.0f * dt);
                float nx = Math::Lerp(cx, target.posX, aPos);
                float ny = Math::Lerp(cy, target.posY, aPos);
                float nz = (std::fabs(target.posZ - cz) < 1.5f) ? Math::Lerp(cz, target.posZ, aPos) : target.posZ;
                iv::SetCarCoordinatesNoOffset(e.handle, nx, ny, nz);

                float nqx, nqy, nqz, nqw;
                Math::QuatSlerp(cqx, cqy, cqz, cqw, tqx, tqy, tqz, tqw, aRot, nqx, nqy, nqz, nqw);
                iv::SetVehicleQuaternion(e.handle, nqx, nqy, nqz, nqw);
                iv::SetCarForwardSpeed(e.handle, Math::Clamp(horizSpeed, 0.0f, 55.0f));
                if (horizSpeed > 0.5f) {
                    iv::SetVehicleSteerBias(e.handle, Math::Clamp(e.data.steerAngle, -0.55f, 0.55f));
                }
            }

            // Steady lights, engine, siren, colors (only update on change / gentle refresh so zero flicker)
            bool lightsOn = (e.data.flags & VF_LIGHTS_ON) != 0;
            bool engineOn = (e.data.flags & VF_ENGINE_ON) != 0;
            bool sirenOn  = (e.data.flags & VF_SIREN_ON)  != 0;

            if (lightsOn != e.lastLightsOn || (nowMs - e.lastLightRefreshMs >= 1000)) {
                e.lastLightsOn       = lightsOn;
                e.lastLightRefreshMs = nowMs;
                iv::ForceCarLights(e.handle, lightsOn ? 2 : 1);
            }
            if (engineOn != e.lastEngineOn) {
                e.lastEngineOn = engineOn;
                iv::SetCarEngineOn(e.handle, engineOn, true);
            }
            if (sirenOn != e.lastSirenOn) {
                e.lastSirenOn = sirenOn;
                iv::SwitchCarSiren(e.handle, sirenOn);
            }
            if (e.data.color1 != e.lastC1 || e.data.color2 != e.lastC2) {
                iv::ChangeCarColour(e.handle, e.data.color1, e.data.color2);
                e.lastC1 = e.data.color1;
                e.lastC2 = e.data.color2;
            }
            if (e.data.color3 != e.lastC3 || e.data.color4 != e.lastC4) {
                iv::SetExtraCarColours(e.handle, e.data.color3, e.data.color4);
                e.lastC3 = e.data.color3;
                e.lastC4 = e.data.color4;
            }
            // Sync door lock / openability state from Host (never lock a car the Partner is currently inside)
            bool doorsLocked = (e.data.flags & VF_DOORS_LOCKED) != 0;
            if (!isHost && e.handle != localVeh && doorsLocked != e.lastDoorsLocked) {
                e.lastDoorsLocked = doorsLocked;
                iv::LockCarDoors(e.handle, doorsLocked ? 2 : 1);
            }
            // Sync vehicle engine health (smoke, stalling, engine fire), burst tyres & broken doors
            // Works in both directions: Host -> Partner and Partner-driven -> Host (never fights local driver)
            bool applyVehDamage = (!isHost || (e.data.ownerPlayerId != 0 && e.handle != localVeh));
            if (applyVehDamage && (e.data.flags & VF_DEAD) == 0 && !iv::IsCarDead(e.handle)) {
                float hostEh = Math::Clamp(e.data.engineHealth, -400.0f, 1000.0f);
                // Detect Pay 'n' Spray or F7 Repair: engineHealth jumped back to full (>=990) from damaged (<850)
                if (hostEh >= 990.0f && e.lastAppliedEngineHealth < 850.0f) {
                    iv::FixCar(e.handle);
                    e.lastAppliedEngineHealth = hostEh;
                    e.lastAppliedDamageMask   = 0;
                    e.lastKnownHealth         = 1000;
                }
                bool crossSmoke = (hostEh < 400.0f) != (e.lastAppliedEngineHealth < 400.0f);
                bool crossFire  = (hostEh < 0.0f)   != (e.lastAppliedEngineHealth < 0.0f);
                if (std::fabs(hostEh - e.lastAppliedEngineHealth) >= 35.0f || crossSmoke || crossFire) {
                    iv::SetEngineHealth(e.handle, hostEh);
                    e.lastAppliedEngineHealth = hostEh;
                    uint32_t curHp = 1000;
                    iv::GetCarHealth(e.handle, &curHp);
                    e.lastKnownHealth = curHp;
                }
                if (e.data.reserved != e.lastAppliedDamageMask) {
                    for (int ti = 0; ti < 4; ++ti) {
                        bool wantBurst = policy::VehicleDamageMask::IsTyreBurst(e.data.reserved, ti);
                        bool hadBurst  = policy::VehicleDamageMask::IsTyreBurst(e.lastAppliedDamageMask, ti);
                        if (wantBurst != hadBurst) {
                            uint32_t wheelIdx = policy::VehicleDamageMask::kWheelIndices[ti];
                            if (wantBurst) iv::BurstCarTyre(e.handle, wheelIdx);
                            else           iv::FixCarTyre(e.handle, wheelIdx);
                        }
                        bool wantDoorDmg = policy::VehicleDamageMask::IsDoorBroken(e.data.reserved, ti);
                        bool hadDoorDmg  = policy::VehicleDamageMask::IsDoorBroken(e.lastAppliedDamageMask, ti);
                        if (wantDoorDmg && !hadDoorDmg) {
                            iv::BreakCarDoor(e.handle, static_cast<uint32_t>(ti), true);
                        }
                    }
                    e.lastAppliedDamageMask = e.data.reserved;
                }
                // Explicit car fire sync: ignite or extinguish to match owner's VF_ON_FIRE state
                bool wantFire = (e.data.flags & VF_ON_FIRE) != 0;
                bool hasFire  = iv::IsCarOnFire(e.handle);
                if (wantFire && !hasFire) {
                    iv::StartCarFire(e.handle);
                } else if (!wantFire && hasFire) {
                    iv::ExtinguishCarFire(e.handle);
                }
            }
            if ((e.data.flags & VF_DEAD) != 0 && !iv::IsCarDead(e.handle)) {
                // Suppress local explosion probe at this car's coords so the synced
                // car-death blast is never echo-rebroadcast back to the owner.
                explosionHelper_.SuppressAt(cx, cy, cz, nowMs);
                iv::ExplodeCar(e.handle, true, false);
            }

            ++it;
        }
    }

    void SendPartnerDrivenVehicle(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
        if (!iv::IsCharInAnyCar(localPed)) return;
        iv::Vehicle v = 0;
        iv::StoreCarCharIsInNoSave(localPed, &v);
        if (!iv::DoesVehicleExist(v)) return;

        iv::Ped drv = 0;
        iv::GetDriverOfCar(v, &drv);
        if (drv != localPed) return;

        uint32_t netId = GetNetIdForLocalVehicle(v, false);
        if (netId == 0) {
            // Assign Partner-local netId range (0x80000000 | playerId<<16 | counter) so Host can spawn it
            auto it = partnerDrivenNets_.find(v);
            if (it == partnerDrivenNets_.end()) {
                netId = 0x80000000u | ((net.GetLocalPlayerId() & 0xFFu) << 16) | (nextPartnerVehSeq_++ & 0xFFFFu);
                partnerDrivenNets_[v] = netId;
            } else {
                netId = it->second;
            }
        }

        uint32_t curH = 12, curM = 0;
        iv::GetTimeOfDay(&curH, &curM);
        bool isNight = (curH >= 20 || curH < 6);

        VehicleBatchPayload batch{};
        batch.timestampMs    = nowMs;
        batch.count          = 1;
        batch.isFullSnapshot = 0;
        PackVehicleData(v, netId, net.GetLocalPlayerId(), false, true, isNight, nowMs, batch.vehicles[0]);
        net.SendUnreliable(MsgType::VehicleBatch, batch);
    }

    void UpdatePartnerSyncedPeds(uint32_t nowMs, float dt, iv::Ped localPed, NetClient& net) {
        float lx = 0, ly = 0, lz = 0;
        iv::GetCharCoordinates(localPed, &lx, &ly, &lz);

        size_t activeSpawnedPeds = 0;
        for (const auto& kv : partnerPeds_) {
            if (iv::DoesCharExist(kv.second.handle)) ++activeSpawnedPeds;
        }
        static constexpr size_t kMaxPartnerSpawnedPeds = 22;

        // Only expire stale peds while Host is actively streaming batches (pause-menu safe)
        const bool hostStreamingPeds = (lastAnyPedBatchRecvMs_ != 0 && (nowMs - lastAnyPedBatchRecvMs_) < 1500);

        for (auto it = partnerPeds_.begin(); it != partnerPeds_.end();) {
            SyncedPedEntry& e = it->second;
            float distToLocal = Math::Dist3D(lx, ly, lz, e.data.posX, e.data.posY, e.data.posZ);
            bool isDeadPed = ((e.data.flags & NPF_DEAD) != 0) || (iv::DoesCharExist(e.handle) && iv::IsCharDead(e.handle));
            bool isImportantPed = ((e.data.flags & (NPF_IN_COMBAT | NPF_SHOOTING | NPF_MISSION_PED | NPF_HOSTILE)) != 0) ||
                                  (e.data.vehNetId != 0);
            float maxSpawnDist = isImportantPed ? 130.0f : 85.0f;
            // Keep dead bodies around for 20s and nearby living peds for 12s so neither pops out in front of Partner!
            uint32_t expiryMs = isDeadPed ? 20000u : (distToLocal < 24.0f ? 12000u : (isImportantPed ? 6000u : 5500u));

            bool staleExpired = hostStreamingPeds && (nowMs - e.lastRecvMs > expiryMs);
            if (staleExpired || (distToLocal > maxSpawnDist + 30.0f)) {
                if (e.streamingModel != 0) {
                    iv::MarkModelAsNoLongerNeeded(e.streamingModel);
                    e.streamingModel = 0;
                }
                if (iv::DoesCharExist(e.handle)) {
                    iv::Ped copy = e.handle;
                    if (isDeadPed && distToLocal < 90.0f) {
                        // Let corpses stay on the ground and fade naturally like vanilla GTA IV!
                        iv::MarkCharAsNoLongerNeeded(&copy);
                    } else {
                        iv::DeleteChar(&copy);
                    }
                    if (activeSpawnedPeds > 0) --activeSpawnedPeds;
                }
                it = partnerPeds_.erase(it);
                continue;
            }

            // Spawn synced ped non-blockingly (distance, pool & 32-bit virtual RAM capped)
            if (!iv::DoesCharExist(e.handle)) {
                bool isMissionOrCombat = (e.data.flags & (NPF_MISSION_PED | NPF_IN_COMBAT | NPF_SHOOTING)) != 0;
                if (distToLocal > maxSpawnDist ||
                    activeSpawnedPeds >= 32u ||
                    (!isMissionOrCombat && (activeSpawnedPeds >= kMaxPartnerSpawnedPeds || telem::GetAvailVirtualMB() < 450u))) {
                    ++it;
                    continue;
                }
                if (e.nextSpawnTryMs != 0 && static_cast<int32_t>(nowMs - e.nextSpawnTryMs) < 0) {
                    ++it;
                    continue;
                }
                uint32_t model = e.data.modelHash;
                if (model == 0 || model == iv::Models::PLAYER_NIKO || model == iv::Joaat("player") ||
                    !iv::IsModelInCdimage(model) || !iv::IsThisModelAPed(model)) {
                    model = iv::Models::MultiplayerMale();
                }
                if (e.streamingModel != model) {
                    if (e.streamingModel != 0) {
                        iv::MarkModelAsNoLongerNeeded(e.streamingModel);
                    }
                    e.streamingModel = model;
                    e.streamStartMs  = nowMs;
                    iv::RequestModel(model);
                }
                if (!iv::HasModelLoaded(model)) {
                    if (nowMs >= e.streamStartMs && (nowMs - e.streamStartMs > 4000)) {
                        ++deepCounters_.modelTimeouts;
                        iv::MarkModelAsNoLongerNeeded(model);
                        e.streamingModel = 0;
                        e.nextSpawnTryMs = nowMs + 1500;
                    }
                    ++it;
                    continue;
                }
                iv::Ped p = 0;
                iv::CreateChar(4, model, e.data.posX, e.data.posY, e.data.posZ, &p, true);
                iv::MarkModelAsNoLongerNeeded(model);
                e.streamingModel = 0;
                if (!iv::DoesCharExist(p)) {
                    ++deepCounters_.spawnFailures;
                    e.nextSpawnTryMs = nowMs + 1500;
                    ++it;
                    continue;
                }
                ++activeSpawnedPeds;
                iv::SetCharDefaultComponentVariation(p);
                iv::SetCharAsMissionChar(p);
                iv::SetBlockingOfNonTemporaryEvents(p, true);
                iv::SetCharDropsWeaponsWhenDead(p, false);
                e.handle = p;
                e.lastKnownHealth = (e.data.health > 0) ? static_cast<uint32_t>(e.data.health) : 200u;
                iv::SetCharHealth(p, e.lastKnownHealth);
            }

            // Detect Partner damage dealt to this synced ped -> relay to Host!
            // Run even if the lethal shot killed the ped on this exact frame so
            // one-shot headshots still relay EntityDamage and arm lethal-blow grace.
            if ((e.data.flags & NPF_DEAD) == 0 &&
                !policy::CollisionAndDamageGuard::IsWithinLethalBlowGrace(e.lethalHitMs, nowMs)) {
                uint32_t curHp = 0;
                iv::GetCharHealth(e.handle, &curHp);
                bool hitByLocal = iv::HasCharBeenDamagedByChar(e.handle, localPed, false);
                if (hitByLocal) {
                    iv::ClearCharLastDamageEntity(e.handle);
                    int delta = static_cast<int>(e.lastKnownHealth) - static_cast<int>(curHp);
                    bool deadNow = (curHp == 0 || iv::IsCharDead(e.handle));
                    if (deadNow && delta < 200) delta = 200;
                    else if (delta < 18) delta = 25;
                    EntityDamagePayload dmg{};
                    dmg.attackerPlayerId = net.GetLocalPlayerId();
                    dmg.targetNetId      = e.netId;
                    iv::GetCurrentCharWeapon(localPed, &dmg.weaponHash);
                    dmg.damage           = static_cast<int16_t>(std::min(delta, 500));
                    dmg.isVehicle        = 0;
                    dmg.isHeadshot       = (deadNow || curHp <= 100 || delta >= 100) ? 1 : 0;
                    net.SendReliable(MsgType::EntityDamage, dmg);
                    if (deadNow) {
                        e.lethalHitMs = (nowMs != 0) ? nowMs : 1u;
                    }
                    // Let Euphoria punch/shot hit-react & ragdoll animations play out naturally!
                    e.hitReactUntilMs = nowMs + 1400u;
                    e.lastMoveTaskMs  = nowMs + 1400u;
                }
                e.lastKnownHealth = curHp;
            }

            // Lethal-blow grace: never snap/stand a freshly killed ped upright
            // before the Host relays the authoritative NPF_DEAD state.
            if (iv::IsCharDead(e.handle) &&
                policy::CollisionAndDamageGuard::IsWithinLethalBlowGrace(e.lethalHitMs, nowMs)) {
                e.lastKnownHealth = 0;
                ++it;
                continue;
            }

            // Apply authoritative dead / health state from Host
            if ((e.data.flags & NPF_DEAD) != 0) {
                if (!iv::IsCharDead(e.handle)) {
                    iv::SetCharHealth(e.handle, 0);
                }
                ++it;
                continue;
            }
            if (e.data.health >= 101 && e.data.health <= 1000 &&
                (e.hitReactUntilMs == 0 || static_cast<int32_t>(nowMs - e.hitReactUntilMs) >= 0)) {
                uint32_t curHp = 200;
                iv::GetCharHealth(e.handle, &curHp);
                uint32_t hostHp = static_cast<uint32_t>(e.data.health);
                if (curHp > hostHp + 10u) {
                    iv::SetCharHealth(e.handle, hostHp);
                    e.lastKnownHealth = hostHp;
                }
            }

            // Weapon sync (GTA IV unarmed is 0 or 46/0x2E; valid weapons are 1..36 incl. EFLC)
            uint32_t desiredWep = (e.data.weaponHash >= 1u && e.data.weaponHash <= 36u) ? e.data.weaponHash : 0u;
            if (desiredWep != e.lastWeapon) {
                if (desiredWep != 0) {
                    if (!iv::HasCharGotWeapon(e.handle, desiredWep)) {
                        iv::GiveWeaponToChar(e.handle, desiredWep, 250, false);
                    }
                    iv::SetCurrentCharWeapon(e.handle, desiredWep, true);
                } else {
                    iv::SetCurrentCharWeapon(e.handle, 0, true);
                }
                e.lastWeapon = desiredWep;
            }

            // Vehicle seat or on-foot interpolation
            bool inVeh = false;
            if ((e.data.flags & NPF_IN_VEHICLE) != 0 && e.data.vehNetId != 0) {
                iv::Vehicle v = GetLocalVehicleByNetId(e.data.vehNetId, false);
                if (iv::DoesVehicleExist(v)) {
                    inVeh = true;
                    if (!iv::IsCharInCar(e.handle, v)) {
                        if (e.data.seatIndex < 0) iv::WarpCharIntoCar(e.handle, v);
                        else iv::WarpCharIntoCarAsPassenger(e.handle, v, static_cast<uint32_t>(e.data.seatIndex));
                    }
                }
            }

            if (!inVeh) {
                if (iv::IsCharInAnyCar(e.handle)) {
                    iv::WarpCharFromCarToCoord(e.handle, e.data.posX, e.data.posY, e.data.posZ);
                }

                // Render-delayed interpolated pose from the snapshot ring
                ext::PedPose target{};
                ext::PedPose pa{}, pb{};
                float alpha = 0.0f, extrapSec = 0.0f;
                if (e.poses.Sample(nowMs, pa, pb, alpha, extrapSec)) {
                    ext::BlendPedPose(pa, pb, alpha, extrapSec, target);
                } else {
                    target.posX    = e.data.posX;
                    target.posY    = e.data.posY;
                    target.posZ    = e.data.posZ;
                    target.heading = e.data.heading;
                }

                float cx = 0, cy = 0, cz = 0, ch = 0;
                iv::GetCharCoordinates(e.handle, &cx, &cy, &cz);
                iv::GetCharHeading(e.handle, &ch);
                float d = Math::Dist3D(cx, cy, cz, target.posX, target.posY, target.posZ);

                const bool ragdolling = iv::IsPedRagdoll(e.handle);
                const bool inHitReact = (e.hitReactUntilMs != 0 &&
                                         static_cast<int32_t>(nowMs - e.hitReactUntilMs) < 0);

                if (policy::ShouldTeleportSnap(cx - target.posX, cy - target.posY,
                                               cz - target.posZ, e.poses.teleportSnapDist)) {
                    iv::SetCharCoordinatesNoOffset(e.handle, target.posX, target.posY, target.posZ);
                    iv::SetCharHeading(e.handle, target.heading);
                } else if (ragdolling || inHitReact) {
                    // Preserve Euphoria hit-react / punch-stagger / knockdown animations!
                    if (d > 8.0f) {
                        iv::SetCharCoordinatesNoOffset(e.handle, target.posX, target.posY, target.posZ);
                    }
                } else if (d >= 0.45f) {
                    // Use native locomotion so NPCs actually walk, jog & sprint instead of statue-sliding!
                    float spd = std::hypot(e.data.velX, e.data.velY);
                    uint32_t moveSpeed = 2u; // walk
                    if ((e.data.flags & (NPF_IN_COMBAT | NPF_SHOOTING)) != 0 || spd > 2.6f || d > 2.8f) {
                        moveSpeed = 3u; // jog/run
                    }
                    if (spd > 4.6f || d > 4.8f) {
                        moveSpeed = 4u; // sprint
                    }
                    if ((e.data.flags & NPF_SHOOTING) == 0 &&
                        (e.lastMoveTaskMs == 0 || static_cast<int32_t>(nowMs - e.lastMoveTaskMs) >= 320)) {
                        e.lastMoveTaskMs = nowMs;
                        iv::TaskGoStraightToCoord(e.handle, target.posX, target.posY, target.posZ, moveSpeed, 900u);
                    }
                    // Only soft-nudge position if drifting far (>3.2m) so walk cycles never freeze
                    if (d > 3.2f) {
                        float a = 1.0f - std::exp(-6.0f * dt);
                        iv::SetCharCoordinatesNoOffset(e.handle,
                                                       Math::Lerp(cx, target.posX, a),
                                                       Math::Lerp(cy, target.posY, a),
                                                       Math::Lerp(cz, target.posZ, a));
                    }
                } else {
                    // Standing idle: gently match heading only if turned significantly (no pos snap!)
                    float hd = target.heading - ch;
                    while (hd > 180.0f) hd -= 360.0f;
                    while (hd < -180.0f) hd += 360.0f;
                    if (std::fabs(hd) > 14.0f) {
                        float a = 1.0f - std::exp(-8.0f * dt);
                        iv::SetCharHeading(e.handle, Math::LerpAngleDeg(ch, target.heading, a));
                    }
                }

                if ((e.data.flags & NPF_SHOOTING) != 0 && (nowMs - e.lastTaskMs >= 300u)) {
                    e.lastTaskMs = nowMs;
                    iv::TaskShootAtCoord(e.handle, e.data.aimX, e.data.aimY, e.data.aimZ, 350u, 3u);
                } else if ((e.data.flags & NPF_IN_COMBAT) != 0 && e.data.weaponHash != 0 &&
                           d < 0.7f && !ragdolling && !inHitReact && (nowMs - e.lastTaskMs >= 500u)) {
                    e.lastTaskMs = nowMs;
                    iv::TaskAimGunAtCoord(e.handle, e.data.aimX, e.data.aimY, e.data.aimZ, 550u);
                }
            }

            ++it;
        }
    }

    void CheckPartnerVehicleDamage(iv::Ped localPed, NetClient& net) {
        // Filter out accidental bump/ram false damage: while seated, only
        // deliberate shots count; on foot, only real attacks with a weapon.
        const bool localInVeh    = iv::IsCharInAnyCar(localPed);
        const bool localShooting = iv::IsCharShooting(localPed);
        const bool localMelee    = iv::IsCharInMeleeCombat(localPed);
        uint32_t localWeapon = 0;
        iv::GetCurrentCharWeapon(localPed, &localWeapon);
        const bool relayDamage = policy::CollisionAndDamageGuard::ShouldRelayPartnerVehicleDamage(
            localInVeh, localShooting, localMelee, localWeapon);

        for (auto& kv : partnerVehicles_) {
            SyncedVehicleEntry& e = kv.second;
            if (!iv::DoesVehicleExist(e.handle)) continue;
            if (iv::HasCarBeenDamagedByChar(e.handle, localPed)) {
                iv::ClearCarLastDamageEntity(e.handle);
                uint32_t curHp = 1000;
                iv::GetCarHealth(e.handle, &curHp);
                int delta = static_cast<int>(e.lastKnownHealth) - static_cast<int>(curHp);
                e.lastKnownHealth = curHp;
                if (!relayDamage) continue;
                if (delta < 25) delta = 40;

                EntityDamagePayload dmg{};
                dmg.attackerPlayerId = net.GetLocalPlayerId();
                dmg.targetNetId      = e.netId;
                iv::GetCurrentCharWeapon(localPed, &dmg.weaponHash);
                dmg.damage           = static_cast<int16_t>(std::min(delta, 1000));
                dmg.isVehicle        = 1;
                dmg.isHeadshot       = 0;
                net.SendReliable(MsgType::EntityDamage, dmg);
            }
        }
    }

    void SyncPartnerMissionBlips(const WorldStatePayload& ws) {
        uint8_t cnt = std::min<uint8_t>(ws.blipCount, MAX_SYNCED_BLIPS);
        // Diff against existing blips so we never flicker blips or break the active GPS route every second!
        bool unchanged = (cnt == lastSyncedBlipCount_ && syncedBlips_.size() == cnt);
        if (unchanged) {
            for (uint8_t i = 0; i < cnt; ++i) {
                const auto& a = ws.blips[i];
                const auto& b = lastSyncedBlips_[i];
                if (a.color != b.color || a.sprite != b.sprite || a.isMission != b.isMission ||
                    Math::Dist3D(a.x, a.y, a.z, b.x, b.y, b.z) > 2.5f) {
                    unchanged = false;
                    break;
                }
            }
        }
        if (unchanged) return;

        CleanupSyncedBlips();
        lastSyncedBlipCount_ = cnt;
        bool routeAssigned = false;
        for (uint8_t i = 0; i < cnt; ++i) {
            const auto& bd = ws.blips[i];
            lastSyncedBlips_[i] = bd;
            iv::Blip b = 0;
            iv::AddBlipForCoord(bd.x, bd.y, bd.z, &b);
            if (iv::DoesBlipExist(b)) {
                iv::ChangeBlipColour(b, bd.color);
                if (bd.sprite != 0) iv::ChangeBlipSprite(b, bd.sprite);
                iv::SetBlipAsShortRange(b, false);
                if (!routeAssigned && (bd.isMission != 0 || bd.sprite == 8)) {
                    iv::SetRoute(b, true);
                    routeAssigned = true;
                }
                syncedBlips_.push_back(b);
            }
        }
    }

    void TickFadeRegroup(uint32_t nowMs, iv::Ped localPed) {
        if (!fadeRegroup_.active) return;

        // Hard 2.5s safety timeout: NEVER leave the player stuck faded out!
        if (nowMs - fadeRegroup_.startMs >= 2500) {
            iv::DoScreenFadeIn(250);
            iv::SetPlayerControl(iv::GetPlayerId(), true);
            fadeRegroup_.active = false;
            return;
        }

        if (fadeRegroup_.stage == 0) {
            if (iv::IsScreenFadedOut() || (nowMs - fadeRegroup_.startMs >= 400)) {
                iv::RequestCollisionAtPosn(fadeRegroup_.x, fadeRegroup_.y, fadeRegroup_.z);
                bool seated = false;
                if (fadeRegroup_.vehNetId != 0 && fadeRegroup_.seatIndex >= 0) {
                    iv::Vehicle v = GetLocalVehicleByNetId(fadeRegroup_.vehNetId, false);
                    if (iv::DoesVehicleExist(v)) {
                        int useSeat = fadeRegroup_.seatIndex;
                        if (!iv::IsCarPassengerSeatFree(v, static_cast<uint32_t>(useSeat))) {
                            useSeat = -1;
                            uint32_t maxP = 0;
                            iv::GetMaximumNumberOfPassengers(v, &maxP);
                            for (uint32_t s = 0; s < std::min<uint32_t>(maxP, 8); ++s) {
                                if (iv::IsCarPassengerSeatFree(v, s)) { useSeat = static_cast<int>(s); break; }
                            }
                        }
                        if (useSeat >= 0) {
                            iv::LockCarDoors(v, 1);
                            iv::WarpCharIntoCarAsPassenger(localPed, v, static_cast<uint32_t>(useSeat));
                            seated = iv::IsCharInCar(localPed, v);
                        }
                    }
                }
                if (!seated) {
                    if (iv::IsCharInAnyCar(localPed)) {
                        iv::WarpCharFromCarToCoord(localPed, fadeRegroup_.x + 1.8f, fadeRegroup_.y + 1.8f, fadeRegroup_.z + 0.3f);
                    } else {
                        iv::SetCharCoordinates(localPed, fadeRegroup_.x + 1.8f, fadeRegroup_.y + 1.8f, fadeRegroup_.z + 0.3f);
                    }
                }
                iv::DoScreenFadeIn(350);
                fadeRegroup_.stage = (fadeRegroup_.vehNetId != 0 && !seated) ? 2 : 1;
                fadeRegroup_.fadeInStartMs = nowMs;
            }
        } else if (fadeRegroup_.stage == 2) {
            // Vehicle may still be streaming in after a long warp -> seat into free passenger seat once it spawns
            iv::Vehicle v = GetLocalVehicleByNetId(fadeRegroup_.vehNetId, false);
            if (iv::DoesVehicleExist(v)) {
                uint32_t maxP = 0;
                iv::GetMaximumNumberOfPassengers(v, &maxP);
                for (uint32_t s = 0; s < std::min<uint32_t>(maxP, 8); ++s) {
                    if (iv::IsCarPassengerSeatFree(v, s)) {
                        iv::LockCarDoors(v, 1);
                        iv::WarpCharIntoCarAsPassenger(localPed, v, s);
                        break;
                    }
                }
                iv::SetPlayerControl(iv::GetPlayerId(), true);
                fadeRegroup_.active = false;
            } else if (nowMs - fadeRegroup_.fadeInStartMs >= 1500) {
                iv::SetPlayerControl(iv::GetPlayerId(), true);
                fadeRegroup_.active = false;
            }
        } else if (fadeRegroup_.stage == 1) {
            if (iv::IsScreenFadedIn() || (nowMs - fadeRegroup_.fadeInStartMs >= 600)) {
                iv::SetPlayerControl(iv::GetPlayerId(), true);
                fadeRegroup_.active = false;
            }
        }
    }

    void DestroyRemotePlayerVisuals(RemotePlayer& rp) {
        if (rp.streamingModel != 0) {
            iv::MarkModelAsNoLongerNeeded(rp.streamingModel);
            rp.streamingModel = 0;
        }
        if (iv::DoesBlipExist(rp.blip)) {
            iv::RemoveBlip(rp.blip);
            rp.blip = 0;
        }
        if (iv::DoesBlipExist(rp.coordBlip)) {
            iv::RemoveBlip(rp.coordBlip);
            rp.coordBlip = 0;
        }
        if (iv::DoesCharExist(rp.ped)) {
            iv::Ped copy = rp.ped;
            iv::DeleteChar(&copy);
            rp.ped = 0;
        }
        rp.spawnedModel = 0;
    }

    void CleanupRemotePlayers() {
        for (auto& kv : remotePlayers_) {
            DestroyRemotePlayerVisuals(kv.second);
        }
        remotePlayers_.clear();
    }

    void CleanupPartnerEntities() {
        for (auto& kv : partnerVehicles_) {
            if (kv.second.streamingModel != 0) {
                iv::MarkModelAsNoLongerNeeded(kv.second.streamingModel);
                kv.second.streamingModel = 0;
            }
            if (iv::DoesVehicleExist(kv.second.handle)) {
                iv::Vehicle copy = kv.second.handle;
                iv::DeleteCar(&copy);
            }
        }
        partnerVehicles_.clear();
        for (auto& kv : partnerPeds_) {
            if (kv.second.streamingModel != 0) {
                iv::MarkModelAsNoLongerNeeded(kv.second.streamingModel);
                kv.second.streamingModel = 0;
            }
            if (iv::DoesCharExist(kv.second.handle)) {
                iv::Ped copy = kv.second.handle;
                iv::DeleteChar(&copy);
            }
        }
        partnerPeds_.clear();
    }

    void CleanupSyncedBlips() {
        for (iv::Blip b : syncedBlips_) {
            if (iv::DoesBlipExist(b)) iv::RemoveBlip(b);
        }
        syncedBlips_.clear();
        lastSyncedBlipCount_ = 0;
    }

    struct HostVehKinPrev {
        float    lastHeading = 0.0f;
        float    lastSpeed   = 0.0f;
        uint32_t lastMs      = 0;
    };

    struct FadeRegroupState {
        bool     active        = false;
        int      stage         = 0;
        uint32_t startMs       = 0;
        uint32_t fadeInStartMs = 0;
        float    x = 0, y = 0, z = 0;
        uint32_t vehNetId      = 0;
        int8_t   seatIndex     = -2;
    };

    ToastFn toastFn_;

    std::unordered_map<uint32_t, RemotePlayer>       remotePlayers_;
    std::unordered_map<uint32_t, SyncedVehicleEntry> partnerVehicles_;
    std::unordered_map<uint32_t, SyncedPedEntry>     partnerPeds_;
    std::vector<iv::Blip>                            syncedBlips_;

    // Host authoritative entity maps
    uint32_t nextNetId_         = 100;
    uint32_t nextPartnerVehSeq_ = 1;
    std::unordered_map<iv::Vehicle, uint32_t> hostVehHandleToNet_;
    std::unordered_map<uint32_t, iv::Vehicle> hostVehNetToHandle_;
    std::unordered_map<uint32_t, uint32_t>    hostVehOwners_;
    std::unordered_map<iv::Vehicle, HostVehKinPrev> hostVehKinPrev_;
    std::unordered_set<uint32_t>              hostWingmanNets_;
    std::unordered_map<iv::Ped, uint32_t>     hostPedHandleToNet_;
    std::unordered_map<uint32_t, iv::Ped>     hostPedNetToHandle_;
    std::unordered_map<iv::Vehicle, uint32_t> partnerDrivenNets_;

    std::vector<iv::Vehicle> tmpVehs_;
    std::vector<iv::Ped>     tmpPeds_;

    WorldStatePayload lastWorldState_{};
    bool              hasWorldState_ = false;

    bool              hostCutsceneActive_ = false;
    std::string       hostCutsceneName_;
    bool              partnerInCutscene_  = false;
    FadeRegroupState  fadeRegroup_{};

    ext::ExplosionSyncHelper explosionHelper_;
    ext::RadioSyncHelper     radioHelper_;
    policy::WantedSyncGuard  wantedGuard_;

    void SendSyncTelemetry(iv::Ped localPed, NetClient& net) {
        if (!net.IsConnected() || !iv::DoesCharExist(localPed)) return;
        const bool isHost = net.IsHost();

        CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(CoopCmdKind::SyncTelemetry);
        iv::GetCharCoordinates(localPed, &cmd.x, &cmd.y, &cmd.z);
        cmd.seatIndex = -2;
        if (iv::IsCharInAnyCar(localPed)) {
            iv::Vehicle v = 0;
            iv::StoreCarCharIsInNoSave(localPed, &v);
            if (iv::DoesVehicleExist(v)) {
                cmd.netId = GetNetIdForLocalVehicle(v, isHost);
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
        for (const auto& kv : remotePlayers_) {
            if (iv::DoesCharExist(kv.second.ped)) ++visRemotes;
        }
        cmd.flag           = static_cast<uint8_t>(std::min<uint32_t>(visRemotes, 255u));
        cmd.targetPlayerId = static_cast<uint32_t>(remotePlayers_.size());

        uint32_t hp = 0, wanted = 0, hr = 0, mn = 0, weather = 0;
        iv::GetCharHealth(localPed, &hp);
        iv::StoreWantedLevel(iv::GetPlayerId(), &wanted);
        iv::GetTimeOfDay(&hr, &mn);
        iv::GetCurrentWeather(&weather);
        iv::GetAllPedHandles(tmpPeds_);
        iv::GetAllVehicleHandles(tmpVehs_);

        std::snprintf(cmd.text, sizeof(cmd.text),
                      "ep=%d hp=%u w=%u t=%02u:%02u we=%u m=%d c=%d p=%u v=%u sv=%u sp=%u",
                      IVHooks::Instance().GetCurrentEpisodeMemory(),
                      static_cast<unsigned>(std::min<uint32_t>(hp, 999u)),
                      static_cast<unsigned>(std::min<uint32_t>(wanted, 6u)),
                      static_cast<unsigned>(hr % 24u),
                      static_cast<unsigned>(mn % 60u),
                      static_cast<unsigned>(weather & 0xFFu),
                      iv::GetMissionFlag() ? 1 : 0,
                      IsCutsceneActive() ? 1 : 0,
                      static_cast<unsigned>(tmpPeds_.size()),
                      static_cast<unsigned>(tmpVehs_.size()),
                      static_cast<unsigned>(GetSyncedVehicleCount(isHost)),
                      static_cast<unsigned>(GetSyncedPedCount(isHost)));
        net.SendUnreliable(MsgType::CoopCmd, cmd);
    }

    void SendDeepTelemetry(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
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
                localVehNet = GetNetIdForLocalVehicle(v, isHost);
                iv::Ped drv = 0;
                iv::GetDriverOfCar(v, &drv);
                localSeat = (drv == localPed) ? -1 : 0;
            }
        }

        uint32_t streamPending = 0;
        std::vector<telem::RemSnap> rems;
        rems.reserve(remotePlayers_.size());
        for (const auto& kv : remotePlayers_) {
            const RemotePlayer& rp = kv.second;
            if (rp.streamingModel != 0) ++streamPending;
            telem::RemSnap rs{};
            rs.playerId = rp.playerId;
            rs.ageMs = rp.hasState ? (nowMs - rp.lastStateMs) : 99999u;
            rs.stateX = rp.state.posX;
            rs.stateY = rp.state.posY;
            rs.stateZ = rp.state.posZ;
            rs.distState = rp.hasState ? Math::Dist3D(lx, ly, lz, rp.state.posX, rp.state.posY, rp.state.posZ) : 9999.0f;
            rs.pedExists = iv::DoesCharExist(rp.ped) ? 1 : 0;
            if (rs.pedExists) {
                float px = 0, py = 0, pz = 0;
                iv::GetCharCoordinates(rp.ped, &px, &py, &pz);
                rs.pedErr = Math::Dist3D(px, py, pz, rp.state.posX, rp.state.posY, rp.state.posZ);
                rs.pedInCar = iv::IsCharInAnyCar(rp.ped) ? 1 : 0;
            }
            rs.stateInCar = (rp.state.flags & PF_IN_VEHICLE) ? 1 : 0;
            rs.stateVehNet = rp.state.vehNetId;
            rs.streamingModel = rp.streamingModel;
            rs.flags = rp.state.flags;
            rems.push_back(rs);
        }

        std::vector<telem::VehSnap> vehs;
        if (isHost) {
            vehs.reserve(hostVehNetToHandle_.size());
            for (const auto& kv : hostVehNetToHandle_) {
                if (!iv::DoesVehicleExist(kv.second)) continue;
                telem::VehSnap vs{};
                vs.netId = kv.first;
                vs.exists = 1;
                iv::GetCarModel(kv.second, &vs.model);
                iv::GetCarCoordinates(kv.second, &vs.x, &vs.y, &vs.z);
                vs.dist = Math::Dist3D(lx, ly, lz, vs.x, vs.y, vs.z);
                iv::GetCarHealth(kv.second, &vs.hp);
                vs.dead = iv::IsCarDead(kv.second) ? 1 : 0;
                iv::Ped drv = 0;
                iv::GetDriverOfCar(kv.second, &drv);
                vs.hasDrv = iv::DoesCharExist(drv) ? 1 : 0;
                telem::FillVehDoorBits(kv.second, vs);
                vehs.push_back(vs);
            }
        } else {
            vehs.reserve(partnerVehicles_.size());
            for (const auto& kv : partnerVehicles_) {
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
                vs.dist = Math::Dist3D(lx, ly, lz, vs.x, vs.y, vs.z);
                vehs.push_back(vs);
            }
        }

        std::vector<telem::PedSnap> peds;
        if (isHost) {
            peds.reserve(hostPedNetToHandle_.size());
            for (const auto& kv : hostPedNetToHandle_) {
                if (!iv::DoesCharExist(kv.second)) continue;
                telem::PedSnap ps{};
                ps.netId = kv.first;
                ps.exists = 1;
                iv::GetCharCoordinates(kv.second, &ps.x, &ps.y, &ps.z);
                ps.dist = Math::Dist3D(lx, ly, lz, ps.x, ps.y, ps.z);
                iv::GetCharHealth(kv.second, &ps.hp);
                ps.dead = iv::IsCharDead(kv.second) ? 1 : 0;
                ps.combat = iv::IsPedInCombat(kv.second) ? 1 : 0;
                ps.shooting = iv::IsCharShooting(kv.second) ? 1 : 0;
                iv::GetCurrentCharWeapon(kv.second, &ps.weapon);
                peds.push_back(ps);
            }
        } else {
            peds.reserve(partnerPeds_.size());
            for (const auto& kv : partnerPeds_) {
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
                ps.dist = Math::Dist3D(lx, ly, lz, ps.x, ps.y, ps.z);
                peds.push_back(ps);
            }
        }

        // Collect active mission blips on both Host & Partner for exact objective diffing
        std::vector<telem::BlipSnap> blips;
        if (isHost) {
            std::unordered_set<iv::Blip> ownBlips;
            for (const auto& kv : remotePlayers_) {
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
        } else {
            for (iv::Blip b : syncedBlips_) {
                if (!iv::DoesBlipExist(b) || blips.size() >= 4) continue;
                Vec3Native bpos{};
                int32_t col = 0;
                iv::GetBlipCoords(b, &bpos);
                iv::GetBlipColour(b, &col);
                blips.push_back({ bpos.x, bpos.y, bpos.z, iv::GetBlipSprite(b), col });
            }
        }

        iv::GetAllPedHandles(tmpPeds_);
        iv::GetAllVehicleHandles(tmpVehs_);
        telem::EmitFullSnapshot(
            net, localPed, isHost, localVehNet, localSeat, IsCutsceneActive(),
            static_cast<uint32_t>(tmpPeds_.size()),
            static_cast<uint32_t>(tmpVehs_.size()),
            static_cast<uint32_t>(GetSyncedVehicleCount(isHost)),
            static_cast<uint32_t>(GetSyncedPedCount(isHost)),
            static_cast<uint32_t>(blips.size()),
            streamPending, deepCounters_, rems, vehs, peds, blips);
    }

    struct PendingCutsceneRegroup {
        bool     active    = false;
        float    x = 0, y = 0, z = 0;
        uint32_t vehNetId  = 0;
        int8_t   seatIndex = -2;
    };

    void StreamCutsceneSceneAt(float x, float y, float z, bool blockingLoad, bool isScriptExtraRoom = false) {
        if (std::fabs(x) < 0.5f && std::fabs(y) < 0.5f && std::fabs(z) < 0.5f) return;
        iv::RequestCollisionAtPosn(x, y, z);
        // Never overwrite an authoritative script SET_CUTSCENE_EXTRA_ROOM_POS with camera coords!
        if (isScriptExtraRoom || !ScriptEnvSync::Instance().HasPartnerExtraRoom()) {
            iv::SetCutsceneExtraRoomPos(x, y, z);
        }
        uint32_t intr = 0;
        iv::GetInteriorAtCoords(x, y, z, &intr);
        if (intr != 0) {
            iv::ActivateInterior(intr, true);
        }
        if (blockingLoad) {
            iv::LoadScene(x, y, z);
            iv::LoadAllObjectsNow();
        } else {
            iv::StartLoadScene(x, y, z);
        }
        partnerLastCutCamX_ = x;
        partnerLastCutCamY_ = y;
        partnerLastCutCamZ_ = z;
        partnerCutCamLoaded_ = true;
    }

    void StartPartnerCutsceneSequence(const std::string& reqName, float x, float y, float z,
                                      CharStudio& studio, uint32_t nowMs) {
        if (partnerCutsceneStreamingStoryModel_ != 0) {
            iv::MarkModelAsNoLongerNeeded(partnerCutsceneStreamingStoryModel_);
            partnerCutsceneStreamingStoryModel_ = 0;
        }
        partnerCutsceneName_    = reqName;
        partnerCutsceneX_       = x;
        partnerCutsceneY_       = y;
        partnerCutsceneZ_       = z;
        partnerCutsceneStartMs_ = nowMs;
        partnerCutsceneReadyMs_ = nowMs;
        partnerHostNotInCutSinceMs_ = 0;
        partnerCutsceneStage_   = 1;
        partnerCutsceneHostEnded_ = false;
        partnerCutCamLoaded_    = false;
        partnerLastCutCamCheckMs_ = 0;
        partnerLastCutCamX_ = partnerLastCutCamY_ = partnerLastCutCamZ_ = 0.0f;
        partnerInCutscene_      = true;
        studio.SetCutsceneLock(true);
        iv::SetPlayerInvincible(iv::GetPlayerId(), true);

        // Exit vehicle onto safe ground where Partner already stands — NEVER teleport Partner's ped
        // to cutscene camera coords (e.g. mid-air over the ocean on the Platypus ship!).
        iv::Ped me = iv::GetLocalPlayerPed();
        if (iv::DoesCharExist(me) && iv::IsCharInAnyCar(me)) {
            float mx = 0, my = 0, mz = 0;
            iv::GetCharCoordinates(me, &mx, &my, &mz);
            iv::WarpCharFromCarToCoord(me, mx, my, mz + 0.3f);
        }

        GCIV_LOG("WorldSync: Preparing synced cutscene '%s' at (%.1f,%.1f,%.1f)",
                 reqName.c_str(), x, y, z);
        Notify(std::string("Syncing cutscene: ") + reqName);
    }

    void TickPartnerCutscene(uint32_t nowMs, iv::Ped localPed, NetClient& net, CharStudio& studio) {
        iv::Player pid = iv::GetPlayerId();
        uint32_t storyModel = iv::Models::StoryProtagonistForEpisode(IVHooks::Instance().GetCurrentEpisodeMemory());

        // Live fallback from Host's 20Hz PlayerState: if CutsceneEvent(STOP) was ever lost or
        // arrived out of order, detect that Host is no longer in a cutscene after 2.5s so Partner
        // can NEVER get stuck forever on a black standby screen!
        if (!partnerCutsceneHostEnded_ && (nowMs - partnerCutsceneStartMs_) >= 3000u) {
            const RemotePlayer* hostRp = GetHostRemotePlayer();
            if (hostRp && hostRp->hasState && (hostRp->state.flags & PF_IN_CUTSCENE) == 0) {
                if (partnerHostNotInCutSinceMs_ == 0) {
                    partnerHostNotInCutSinceMs_ = nowMs;
                } else if (nowMs - partnerHostNotInCutSinceMs_ >= 2500u) {
                    partnerCutsceneHostEnded_ = true;
                    GCIV_LOG("WorldSync: Detected Host exited cutscene via PlayerState fallback -> unlocking Partner");
                }
            } else {
                partnerHostNotInCutSinceMs_ = 0;
            }
        } else {
            partnerHostNotInCutSinceMs_ = 0;
        }

        if (partnerCutsceneStage_ == 1) {
            if (partnerCutsceneHostEnded_) {
                partnerCutsceneReadyMs_ = nowMs + 100;
                partnerCutsceneStage_ = 7;
                return;
            }
            uint32_t curModel = 0;
            if (iv::DoesCharExist(localPed)) {
                iv::GetCharModel(localPed, &curModel);
            }
            if (curModel != storyModel) {
                if (partnerCutsceneStreamingStoryModel_ != storyModel) {
                    partnerCutsceneStreamingStoryModel_ = storyModel;
                    iv::RequestModel(storyModel);
                }
                if (!iv::HasModelLoaded(storyModel)) {
                    if (nowMs - partnerCutsceneStartMs_ >= 5000) {
                        GCIV_LOG("WorldSync: Story model load timed out before cutscene '%s' -> staying in standby",
                                 partnerCutsceneName_.c_str());
                        iv::MarkModelAsNoLongerNeeded(storyModel);
                        partnerCutsceneStreamingStoryModel_ = 0;
                        partnerCutsceneStage_ = 5;
                    }
                    return;
                }
                iv::ChangePlayerModel(pid, storyModel);
                iv::MarkModelAsNoLongerNeeded(storyModel);
                partnerCutsceneStreamingStoryModel_ = 0;
                partnerCutsceneSwappedModel_ = true;
                // Wait 300ms so GTA IV finishes rebuilding CPlayerPed wardrobe buffers before InitCutscene
                partnerCutsceneReadyMs_ = nowMs + 300;
                partnerCutsceneStage_ = 2;
                return;
            }
            partnerCutsceneReadyMs_ = nowMs + 100;
            partnerCutsceneStage_ = 2;
            return;
        }

        if (partnerCutsceneStage_ == 2) {
            if (partnerCutsceneHostEnded_) {
                partnerCutsceneReadyMs_ = nowMs + 100;
                partnerCutsceneStage_ = 7;
                return;
            }
            if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0) return;
            // Pre-load cutscene room/interior + map geometry ONCE BEFORE InitCutscene (before audio starts!)
            float ex = 0, ey = 0, ez = 0;
            if (ScriptEnvSync::Instance().GetPartnerExtraRoom(ex, ey, ez)) {
                StreamCutsceneSceneAt(ex, ey, ez, true, true);
            } else {
                StreamCutsceneSceneAt(partnerCutsceneX_, partnerCutsceneY_, partnerCutsceneZ_, true, false);
            }
            iv::MakePlayerSafeForCutscene(pid);
            iv::InitCutscene(partnerCutsceneName_.c_str());
            partnerCutsceneStartMs_ = nowMs;
            partnerCutsceneStage_ = 3;
            GCIV_LOG("WorldSync: InitCutscene('%s') called on Partner (scene+interior preloaded)",
                     partnerCutsceneName_.c_str());
            return;
        }

        if (partnerCutsceneStage_ == 3) {
            if (partnerCutsceneHostEnded_) {
                // Host already finished/skipped before our cutscene even started playing!
                GCIV_LOG("WorldSync: Host ended cutscene '%s' during load -> skipping playback cleanly",
                         partnerCutsceneName_.c_str());
                partnerCutsceneReadyMs_ = nowMs + 100;
                partnerCutsceneStage_ = 6;
                return;
            }
            if (iv::HasCutsceneLoaded()) {
                // Start cutscene cleanly with ZERO blocking LoadScene/LoadAllObjectsNow after StartCutscene()
                // so video and audio stay 100% in sync from frame 0!
                iv::StartCutscene();
                iv::DoScreenFadeIn(350);
                partnerCutsceneStartMs_ = nowMs;
                partnerLastCutCamCheckMs_ = nowMs;
                partnerCutsceneStage_ = 4;
                GCIV_LOG("WorldSync: Partner cutscene '%s' PLAYING!", partnerCutsceneName_.c_str());
                telem::EmitEvent(net, partnerCutsceneX_, partnerCutsceneY_, partnerCutsceneZ_,
                                 "CUT_PLAY %s", partnerCutsceneName_.c_str());
            } else if (nowMs - partnerCutsceneStartMs_ >= 7000) {
                GCIV_LOG("WorldSync: Partner cutscene '%s' load timed out (7s) -> staged cleanup",
                         partnerCutsceneName_.c_str());
                telem::EmitEvent(net, partnerCutsceneX_, partnerCutsceneY_, partnerCutsceneZ_,
                                 "CUT_LOAD_TO %s", partnerCutsceneName_.c_str());
                partnerCutsceneReadyMs_ = nowMs + 100;
                partnerCutsceneStage_ = 6;
            }
            return;
        }

        if (partnerCutsceneStage_ == 4) {
            // Do NOT call LoadScene/StartLoadScene/LoadAllObjectsNow during active cutscene playback:
            // blocking streaming stalls the video thread while cutscene audio runs ahead!
            // Only activate an interior if the cutscene camera enters a new interior room.
            if (nowMs - partnerLastCutCamCheckMs_ >= 1000) {
                partnerLastCutCamCheckMs_ = nowMs;
                uint32_t cam = 0;
                iv::GetRootCam(&cam);
                if (cam != 0) {
                    float cx = 0, cy = 0, cz = 0;
                    iv::GetCamPos(cam, &cx, &cy, &cz);
                    uint32_t intr = 0;
                    iv::GetInteriorAtCoords(cx, cy, cz, &intr);
                    if (intr != 0) {
                        iv::ActivateInterior(intr, true);
                    }
                }
            }
            if ((nowMs - partnerCutsceneStartMs_) >= 800 && iv::HasCutsceneFinished()) {
                // Debounce 900ms while Host is still watching so multi-section cutscenes like 'intro'
                // (which briefly report HasCutsceneFinished between sections) don't kick Partner out early!
                if (partnerCutsceneHostEnded_) {
                    partnerCutsceneFinishPendingMs_ = 0;
                    partnerCutsceneReadyMs_ = nowMs + 250;
                    partnerCutsceneStage_ = 6;
                    GCIV_LOG("WorldSync: Partner cutscene '%s' skipped after Host ended -> staged clear",
                             partnerCutsceneName_.c_str());
                } else {
                    if (partnerCutsceneFinishPendingMs_ == 0) {
                        partnerCutsceneFinishPendingMs_ = nowMs;
                    } else if (nowMs - partnerCutsceneFinishPendingMs_ >= 900) {
                        partnerCutsceneFinishPendingMs_ = 0;
                        partnerCutsceneReadyMs_ = nowMs + 250;
                        partnerCutsceneStage_ = 6;
                        GCIV_LOG("WorldSync: Partner cutscene '%s' finished/skipped natively -> staged clear",
                                 partnerCutsceneName_.c_str());
                    }
                }
            } else {
                partnerCutsceneFinishPendingMs_ = 0;
            }
            return;
        }

        // Stage 6: Only called AFTER HasCutsceneFinished() is true (never mid-playback!).
        // Advance stage FIRST so nothing can ever loop; call ClearCutscene() cleanly.
        if (partnerCutsceneStage_ == 6) {
            if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0) return;
            bool waitHost = (!partnerCutsceneHostEnded_ && !queuedCutscenePending_);
            partnerCutsceneStage_ = waitHost ? 5 : 7;
            partnerCutsceneReadyMs_ = nowMs + 500;
            iv::ClearCutscene();
            if (waitHost) {
                iv::DoScreenFadeOut(250);
                iv::SetPlayerControl(pid, false);
                GCIV_LOG("WorldSync: Partner skipped early -> holding in standby until Host finishes cutscene");
                return;
            }
            GCIV_LOG("WorldSync: ClearCutscene() completed cleanly -> 500ms settle before MP restore");
            return;
        }

        // Stage 5: Standby while waiting for Host to finish cutscene (keeps Partner locked & synced)
        if (partnerCutsceneStage_ == 5) {
            iv::SetPlayerControl(pid, false);
            if (partnerCutsceneHostEnded_ || queuedCutscenePending_) {
                partnerCutsceneReadyMs_ = nowMs + 250;
                partnerCutsceneStage_ = 7;
            }
            return;
        }

        // Stage 7: 500ms after ClearCutscene(), either start queued cutscene or safely restore MP character
        if (partnerCutsceneStage_ == 7) {
            if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0) return;
            if (queuedCutscenePending_) {
                queuedCutscenePending_ = false;
                std::string nextName = queuedCutsceneName_;
                queuedCutsceneName_.clear();
                StartPartnerCutsceneSequence(nextName, queuedCutsceneX_, queuedCutsceneY_, queuedCutsceneZ_,
                                             studio, nowMs);
                return;
            }
            iv::SetPlayerInvincible(pid, false);
            iv::SetPlayerControl(pid, true);
            iv::DoScreenFadeIn(350);
            if (partnerCutsceneSwappedModel_) {
                partnerCutsceneSwappedModel_ = false;
                studio.RestoreLocalProfileAfterCutscene();
            } else {
                studio.SetCutsceneLock(false);
            }
            partnerCutsceneReadyMs_ = nowMs + 450;
            partnerCutsceneStage_ = 8;
            GCIV_LOG("WorldSync: Post-cutscene MP profile restore triggered -> 450ms settle before regroup");
            return;
        }

        // Stage 8: 450ms after ChangePlayerModel(), finish cleanup, re-enable controls, and run deferred regroup
        if (partnerCutsceneStage_ == 8) {
            if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0) return;
            partnerInCutscene_ = false;
            partnerCutsceneStage_ = 0;
            partnerCutsceneName_.clear();
            partnerCutsceneFinishPendingMs_ = 0;
            // ChangePlayerModel can clear IS_PLAYER_CONTROL_ON asynchronously — re-enable cleanly here!
            iv::SetPlayerControl(pid, true);
            iv::SetPlayerInvincible(pid, false);
            iv::DoScreenFadeIn(300);
            ScriptEnvSync::Instance().FlushDeferredPartnerIplRemovals();
            if (queuedCutscenePending_) {
                queuedCutscenePending_ = false;
                std::string nextName = queuedCutsceneName_;
                queuedCutsceneName_.clear();
                StartPartnerCutsceneSequence(nextName, queuedCutsceneX_, queuedCutsceneY_, queuedCutsceneZ_,
                                             studio, nowMs);
                return;
            }
            if (pendingRegroupAfterCutscene_.active) {
                PendingCutsceneRegroup rg = pendingRegroupAfterCutscene_;
                pendingRegroupAfterCutscene_.active = false;
                BeginFadeRegroup(rg.x, rg.y, rg.z, rg.vehNetId, rg.seatIndex, nowMs);
            }
            GCIV_LOG("WorldSync: Cutscene teardown & regroup complete");
            return;
        }
    }

    telem::DeepCounters deepCounters_{};
    uint32_t hostCutsceneEndPendingMs_ = 0;
    int      partnerCutsceneStage_     = 0;
    uint32_t partnerCutsceneStartMs_   = 0;
    uint32_t partnerCutsceneReadyMs_   = 0;
    uint32_t partnerCutsceneFinishPendingMs_ = 0;
    uint32_t partnerHostNotInCutSinceMs_ = 0;
    uint32_t partnerCutsceneStreamingStoryModel_ = 0;
    bool     partnerCutsceneSwappedModel_ = false;
    bool     partnerCutsceneHostEnded_    = false;
    float    partnerCutsceneX_ = 0, partnerCutsceneY_ = 0, partnerCutsceneZ_ = 0;
    std::string partnerCutsceneName_;
    bool     partnerCutCamLoaded_      = false;
    uint32_t partnerLastCutCamCheckMs_ = 0;
    float    partnerLastCutCamX_ = 0, partnerLastCutCamY_ = 0, partnerLastCutCamZ_ = 0;
    bool     queuedCutscenePending_    = false;
    std::string queuedCutsceneName_;
    float    queuedCutsceneX_ = 0, queuedCutsceneY_ = 0, queuedCutsceneZ_ = 0;
    PendingCutsceneRegroup pendingRegroupAfterCutscene_{};
    uint32_t lastPlayerSendMs_     = 0;
    uint32_t lastShotSentMs_       = 0;
    uint32_t lastWorldSendMs_      = 0;
    uint32_t lastVehSendMs_        = 0;
    uint32_t lastPedSendMs_        = 0;
    uint32_t lastCleanWorldMs_     = 0;
    uint32_t lastPartnerVehSendMs_ = 0;
    uint32_t lastSyncTelemMs_      = 0;
    uint32_t lastDeepTelemMs_      = 0;
    uint32_t lastAnyVehBatchRecvMs_ = 0;
    uint32_t lastAnyPedBatchRecvMs_ = 0;
    uint32_t lastEnemyScaleMs_      = 0;
    std::unordered_set<iv::Ped> hostScaledEnemies_;
    std::vector<iv::Ped>        hostReinforcementPeds_;
    uint32_t lastPartnerReviveMs_       = 0;
    uint32_t partnerReviveShieldUntilMs_ = 0;
    bool     partnerReviveShieldActive_  = false;
    SyncedBlipData lastSyncedBlips_[MAX_SYNCED_BLIPS]{};
    uint8_t        lastSyncedBlipCount_ = 0;
};

} // namespace gciv
