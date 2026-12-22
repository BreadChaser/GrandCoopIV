#pragma once

#include "../shared/remote_catchup_policy.hpp"
#include "../shared/car_entry_policy.hpp"
#include "../shared/remote_anim_policy.hpp"
#include "../shared/remote_fall_policy.hpp"

// Remote-player replication: spawn / interpolate / animate Partner avatars,
// manage their blips and floating nametags, and clean their visuals up. Owned
// by WorldSync, which injects the few cross-cutting lookups it needs.

#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"
#include "char_studio.hpp"
#include "deep_telemetry.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "avatar_model_hold.hpp"
#include "mission_vehicle_seats.hpp"
#include "net_client.hpp"
#include "player_damage_sync.hpp"
#include "remote_protagonist.hpp"
#include "weapon_anim_sync.hpp"
#include "world_env_helpers.hpp"
#include "world_sync_ext.hpp"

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

struct RemotePlayer {
    uint32_t           playerId = 0;
    std::string        username;
    bool               isHost = false;
    uint8_t            episode = 0;

    PlayerStatePayload state{};
    bool               hasState = false;
    uint32_t           lastStateMs = 0;
    policy::LatestSequence stateSequence;

    iv::Ped            ped = 0;
    iv::Blip           blip = 0;
    iv::Blip           coordBlip = 0;
    uint32_t           lastCoordBlipMs = 0;
    uint32_t           spawnedModel = 0;
    uint32_t           streamingModel = 0;
    uint32_t           streamStartMs = 0;
    uint32_t           lastStreamNudgeMs = 0;
    uint32_t           nextSpawnTryMs = 0;
    bool               fallbackToMp = false;
    uint32_t           fallbackUntilMs = 0;
    uint32_t           upgradeStreamModel = 0;
    uint32_t           upgradeStreamStartMs = 0;
    uint32_t           upgradeLastNudgeMs = 0;
    uint8_t            upgradeFailCount = 0;
    bool               loadCollisionActive = false;
    bool               loggedFirstState = false;
    uint32_t           seatMissNet = 0;   // car net id last reported missing on this screen
    uint32_t           seatMissSinceMs = 0; // when the current missing car first went missing
    uint32_t           seatBlockNet = 0;  // car net id whose seat was last reported taken
    uint32_t           lastDiagLogMs = 0;
    uint32_t           appliedProfileVer = 0;
    uint32_t           lastWeapon = 0;
    uint32_t           lastTaskMs = 0;
    ext::PlayerPoseRing poses;
    bool               lastCollisionRelaxed = false;
    bool               lastJumping = false;
    uint32_t           carEnterAnimStartMs = 0;
    iv::Vehicle        carEnterVehicle     = 0;
    int8_t             carEnterSeat        = -2;
    uint32_t           carExitAnimStartMs  = 0;
    bool               lastClimbing        = false;
    uint32_t           ragdollTaskMs       = 0;
    policy::RemoteFallPolicy::RagdollGate ragdollGate;
    policy::RemoteFallPolicy::UnwantedRagdoll unwantedRagdoll;
    uint32_t           relaxBlockedUntilMs = 0;
    uint32_t           coverTaskMs         = 0;
    uint32_t           walkStartMs         = 0; // waiting for the gait before the first go-to order
    uint32_t           walkOrders          = 0;
    uint32_t           lastMovingMs        = 0; // the player last moved on foot
    policy::ProtagonistWalkWatch walkWatch;
    uint32_t           lastWalkTaskMs      = 0;
    uint32_t           lastWalkMode        = 0;
    float              lastWalkGoalX       = 0.0f;
    float              lastWalkGoalY       = 0.0f;
    float              lastWalkGoalZ       = 0.0f;
    float              moveMult            = 1.0f;  // stride speed applied to catch up
    uint32_t           snapCount           = 0;     // teleport corrections (read by AnimAudit)
    float              lastSnapDist        = 0.0f;
    uint32_t           spawnMs             = 0;
    bool               physicsWoken        = false;
    uint32_t           lastVertSnapMs      = 0;
    uint32_t           lastAmmoTopUpMs     = 0;
    uint32_t           lastBulletShotMs    = 0;
    uint32_t           playerHitReactionEnd = 0;
    bool               acceptsPlayerDamage = false;
    ReloadPlayback     reload;
    policy::AimShootAnimPolicy::Mode lastAimMode = policy::AimShootAnimPolicy::Mode::Idle;
    float              lastAimX            = 0.0f;
    float              lastAimY            = 0.0f;
    float              lastAimZ            = 0.0f;
};

class RemotePlayerSync {
    using WalkWatch = policy::ProtagonistWalkWatch;
public:
    struct Hooks {
        std::function<iv::Vehicle(uint32_t netId, bool isHost)> getLocalVehicleByNetId;
        std::function<bool()> cutsceneActive;
        std::function<bool()> freePedPoolSlot;
        telem::DeepCounters* deepCounters = nullptr;
    };

    bool HasPendingModelLoad() const {
        for (const auto& kv : players_) {
            if (kv.second.streamingModel != 0 || kv.second.upgradeStreamModel != 0) return true;
        }
        return false;
    }

    void Configure(Hooks hooks) { hooks_ = std::move(hooks); }

    std::unordered_map<uint32_t, RemotePlayer>& Players() { return players_; }
    const std::unordered_map<uint32_t, RemotePlayer>& Players() const { return players_; }
    PlayerDamageSync& Damage() { return playerDamage_; }

    void RecoverProtagonist() { protagonist_.Recover(); }

    void CollectReservedPeds(std::unordered_set<iv::Ped>& keep) const {
        for (const auto& kv : players_) {
            if (kv.second.ped) keep.insert(kv.second.ped);
        }
        if (protagonist_.ReservedPed()) keep.insert(protagonist_.ReservedPed());
    }

    void SetHostPlayerId(uint32_t hostId) {
        hostPlayerId_ = hostId;
        for (auto& kv : players_) {
            kv.second.isHost = policy::RemoteRosterPolicy::ResolveIsHost(
                kv.first, hostPlayerId_, kv.second.isHost);
            if (iv::DoesBlipExist(kv.second.blip)) {
                iv::ChangeBlipColour(kv.second.blip, kv.second.isHost ? 5 : 3);
            }
            if (iv::DoesBlipExist(kv.second.coordBlip)) {
                iv::ChangeBlipColour(kv.second.coordBlip, kv.second.isHost ? 5 : 3);
            }
        }
    }

    uint32_t HostPlayerId() const { return hostPlayerId_; }

    const RemotePlayer* GetHost(bool localIsHost = false) const {
        const bool hasAuth = (hostPlayerId_ != 0u && players_.find(hostPlayerId_) != players_.end());
        uint32_t flaggedId = 0u;
        uint32_t soleId = (players_.size() == 1u && players_.begin()->second.hasState)
                              ? players_.begin()->first : 0u;
        for (const auto& kv : players_) {
            if (kv.second.isHost) { flaggedId = kv.first; break; }
        }
        uint32_t chosen = policy::RemoteRosterPolicy::SelectHostPlayerId(
            hostPlayerId_, hasAuth, flaggedId, localIsHost, soleId);
        if (chosen == 0u) return nullptr;
        auto it = players_.find(chosen);
        return (it != players_.end()) ? &it->second : nullptr;
    }

    void DestroyVisuals(RemotePlayer& rp) {
        rp.reload.Reset();
        rp.walkWatch.Reset();
        if (rp.streamingModel != 0) {
            modelHold_.Release(rp.streamingModel);
            rp.streamingModel = 0;
        }
        if (rp.upgradeStreamModel != 0) {
            modelHold_.Release(rp.upgradeStreamModel);
            rp.upgradeStreamModel = 0;
        }
        if (iv::DoesBlipExist(rp.blip)) {
            iv::RemoveBlip(rp.blip);
            rp.blip = 0;
        }
        if (iv::DoesBlipExist(rp.coordBlip)) {
            iv::RemoveBlip(rp.coordBlip);
            rp.coordBlip = 0;
        }
        if (rp.ped && rp.spawnedModel == iv::Models::PLAYER_NIKO) {
            protagonist_.Park(rp.ped);
            rp.ped = 0;
        } else if (rp.ped != 0) {
            if (iv::DoesCharExist(rp.ped)) {
                if (rp.loadCollisionActive) {
                    iv::SetLoadCollisionForCharFlag(rp.ped, false);
                    rp.loadCollisionActive = false;
                }
                if (iv::IsCharInAnyCar(rp.ped)) {
                    float px = 0, py = 0, pz = 0;
                    iv::GetCharCoordinates(rp.ped, &px, &py, &pz);
                    iv::WarpCharFromCarToCoord(rp.ped, px, py, pz + 1.0f);
                }
            }
            // Always call DeleteChar even if !DoesCharExist so CScriptEntities (0x012BD0C4)
            // reclaims the stale script-entity slot instead of leaking it!
            iv::Ped copy = rp.ped;
            iv::DeleteChar(&copy);
            GCIV_LOG("WorldSync: removed remote ped=%d id=%u model=0x%08X stillExists=%d", rp.ped, rp.playerId,
                     rp.spawnedModel, iv::DoesCharExist(rp.ped) ? 1 : 0);
            rp.ped = 0;
        }
        rp.loadCollisionActive = false;
        rp.spawnedModel = 0;
        rp.acceptsPlayerDamage = false;
        rp.playerHitReactionEnd = 0;
    }

    void Cleanup() {
        for (auto& kv : players_) {
            DestroyVisuals(kv.second);
        }
        players_.clear();
        modelHold_.Drop();
        hostPlayerId_ = 0;
        playerDamage_.Reset();
    }

    // --- Remote Player Spawning, Smooth Interpolation & Nametags ---
    void Update(uint32_t nowMs, float dt, iv::Ped localPed, CharStudio& studio,
                NetClient& net, bool isHost, bool remoteProtagonist) {
        const bool cutsceneActive = hooks_.cutsceneActive ? hooks_.cutsceneActive() : false;
        const bool canPlay = !cutsceneActive && iv::IsScreenFadedIn();
        if (!isHost || players_.empty()) modelHold_.Drop();
        float lx = 0, ly = 0, lz = 0;
        iv::GetCharCoordinates(localPed, &lx, &ly, &lz);

        const uint32_t netHostId = net.GetHostPlayerId();
        if (netHostId != 0u && netHostId != hostPlayerId_) {
            SetHostPlayerId(netHostId);
        }

        const int episode = IVHooks::Instance().GetCurrentEpisodeMemory(-1);
        // Release the outgoing Host before another peer can claim the slot.
        for (auto& entry : players_) {
            auto& rp = entry.second;
            if (rp.spawnedModel == iv::Models::PLAYER_NIKO &&
                (!policy::RemoteProtagonistPolicy::Eligible(remoteProtagonist, isHost, netHostId,
                    rp.playerId, rp.state.modelHash, episode, rp.episode) ||
                 !protagonist_.Active(rp.ped, localPed, episode))) DestroyVisuals(rp);
        }

        // Handle stale peers safely: despawn visuals after 25s silence, ONLY evict
        // non-host ghosts after 60s; NEVER erase the active Mission Host during a load fade!
        for (auto it = players_.begin(); it != players_.end(); ) {
            RemotePlayer& rp = it->second;
            const bool rpIsHost = rp.isHost || (hostPlayerId_ != 0u && rp.playerId == hostPlayerId_);
            const auto action = policy::RemoteRosterPolicy::DecideStaleAction(
                cutsceneActive, rp.hasState, rpIsHost, rp.lastStateMs, nowMs);
            if (action == policy::RemoteRosterPolicy::StaleAction::EvictEntry) {
                GCIV_LOG("WorldSync: Evicting stale ghost remote id=%u '%s' (no state for %dms)",
                         rp.playerId, rp.username.c_str(),
                         policy::RemoteRosterPolicy::WrapDiffMs(nowMs, rp.lastStateMs));
                DestroyVisuals(rp);
                it = players_.erase(it);
                continue;
            }
            if (action == policy::RemoteRosterPolicy::StaleAction::DespawnVisualsOnly) {
                if (rp.ped != 0 || rp.blip != 0 || rp.coordBlip != 0 ||
                    rp.streamingModel != 0 || rp.upgradeStreamModel != 0) {
                    DestroyVisuals(rp);
                }
            }
            ++it;
        }

        for (auto& kv : players_) {
            RemotePlayer& rp = kv.second;
            if (!rp.hasState) continue;
            const bool rpIsHost = rp.isHost || (hostPlayerId_ != 0u && rp.playerId == hostPlayerId_);
            if (policy::RemoteRosterPolicy::DecideStaleAction(
                    cutsceneActive, rp.hasState, rpIsHost, rp.lastStateMs, nowMs) ==
                policy::RemoteRosterPolicy::StaleAction::DespawnVisualsOnly) {
                continue;
            }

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
            const bool exactHost = policy::RemoteProtagonistPolicy::Eligible(
                remoteProtagonist && !protagonist_.Blocked(), isHost, netHostId,
                rp.playerId, desiredModel, episode, rp.episode) &&
                (rp.spawnedModel == iv::Models::PLAYER_NIKO ||
                 (canPlay && !studio.HasPendingModelLoad() && studio.MsSinceDisturbance(nowMs) >= 300u &&
                  !iv::IsCharDead(localPed) && iv::GetPlayerId() == 0 &&
                  policy::RemoteProtagonistPolicy::CanSpawnWhileSeated(
                      iv::IsCharInAnyCar(localPed), protagonist_.Parked()) &&
                  iv::IsPlayerControlOn(0)));
            if (desiredModel == iv::Models::PLAYER_NIKO && (!exactHost || !iv::IsModelInCdimage(desiredModel))) {
                if (exactHost) protagonist_.Fail("player model unavailable");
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
            if (desiredModel != iv::Models::PLAYER_NIKO &&
                (!desiredModel || !iv::IsModelInCdimage(desiredModel) || !iv::IsThisModelAPed(desiredModel))) {
                desiredModel = iv::Models::MultiplayerMale();
            }
            const uint32_t realDesiredModel = desiredModel;
            const bool screenFadedIn = iv::IsScreenFadedIn();
            const bool multiplayerModel = realDesiredModel == iv::Models::MultiplayerMale() ||
                                          realDesiredModel == iv::Models::MultiplayerFemale();
            const bool needsAvatar = !iv::DoesCharExist(rp.ped);
            const bool checkHostBudget = isHost && (rp.fallbackToMp || (needsAvatar && multiplayerModel));
            const bool useExactModel = !checkHostBudget || policy::RemoteAvatarStreamingPolicy::CanUseExactHostAvatar(
                telem::GetAvailVirtualMB());
            if (!rp.fallbackToMp && needsAvatar && multiplayerModel && !useExactModel) {
                modelHold_.Drop();
                // Avoid streaming a new MP model under address space pressure.
                telem::EmitEvent(net, lx, ly, lz, "AVATAR_STANDIN id=%u vm=%u", rp.playerId,
                                 telem::GetAvailVirtualMB());
                rp.fallbackToMp    = true;
                rp.fallbackUntilMs = nowMs + 15000u;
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

            // Background fallback -> real model upgrade: strictly gated on faded-in, non-cutscene,
            // comfortable 32-bit RAM, every 5 min after 2 failed attempts, ZERO 2s RequestModel re-calls (prevents
            // CScriptEntities multi-thread refcount pinning!), and ALWAYS released if preconditions fail.
            const bool upgradeSafe = !cutsceneActive && screenFadedIn && useExactModel;
            const bool wantUpgrade = rp.fallbackToMp && realDesiredModel != desiredModel &&
                iv::DoesCharExist(rp.ped) && upgradeSafe && distToState < 140.0f &&
                (rp.fallbackUntilMs == 0 || static_cast<int32_t>(nowMs - rp.fallbackUntilMs) >= 0);
            if (wantUpgrade) {
                if (rp.upgradeStreamModel != realDesiredModel) {
                    if (rp.upgradeStreamModel != 0) {
                        modelHold_.Release(rp.upgradeStreamModel);
                    }
                    rp.upgradeStreamModel   = realDesiredModel;
                    rp.upgradeStreamStartMs = nowMs;
                    modelHold_.Request(realDesiredModel);
                    GCIV_LOG("WorldSync: loading the real model 0x%08X for remote id=%u", realDesiredModel, rp.playerId);
                }
                if (iv::HasModelLoaded(realDesiredModel)) {
                    GCIV_LOG("WorldSync: Upgraded remote id=%u '%s' from fallback to real model 0x%08X",
                             rp.playerId, rp.username.c_str(), realDesiredModel);
                    rp.fallbackToMp       = false;
                    rp.fallbackUntilMs    = 0;
                    rp.upgradeFailCount   = 0;
                    rp.upgradeStreamModel = 0;
                    DestroyVisuals(rp);
                    rp.streamingModel     = realDesiredModel;
                    rp.streamStartMs      = nowMs;
                    desiredModel          = realDesiredModel;
                } else if (static_cast<int32_t>(nowMs - rp.upgradeStreamStartMs) > 8000) {
                    modelHold_.Release(rp.upgradeStreamModel);
                    rp.upgradeStreamModel = 0;
                    ++rp.upgradeFailCount;
                    GCIV_LOG("WorldSync: real model 0x%08X for remote id=%u did not load, try %u", realDesiredModel,
                             rp.playerId, static_cast<unsigned>(rp.upgradeFailCount));
                    rp.fallbackUntilMs    = nowMs + (rp.upgradeFailCount < 2u ? 60000u : 300000u);
                }
            } else if (rp.upgradeStreamModel != 0) {
                modelHold_.Release(rp.upgradeStreamModel);
                rp.upgradeStreamModel = 0;
            }

            // If partner is far away, avoid pinning a mission ped or in-flight RequestModel in an
            // unstreamed chunk (Host uses 150m/180m hysteresis to stop boundary respawn thrashing);
            // keep a live coord blip on the minimap instead so they are always visible on radar.
            const float farDespawnDist = isHost
                ? (iv::DoesCharExist(rp.ped) ? 180.0f : 150.0f)
                : 220.0f;
            if (distToState > farDespawnDist) {
                if (rp.ped != 0 || rp.streamingModel != 0 || rp.upgradeStreamModel != 0) {
                    DestroyVisuals(rp);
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
                DestroyVisuals(rp);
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

                // Never hold STRFLAG_MISSION_REQUIRED across a mission/cutscene fade!
                if (!screenFadedIn || cutsceneActive) {
                    if (rp.streamingModel != 0) {
                        modelHold_.Release(rp.streamingModel);
                        rp.streamingModel = 0;
                    }
                    continue;
                }

                if (rp.streamingModel != desiredModel) {
                    if (rp.streamingModel != 0) {
                        modelHold_.Release(rp.streamingModel);
                    }
                    rp.streamingModel    = desiredModel;
                    rp.streamStartMs     = nowMs;
                    modelHold_.Request(desiredModel);
#ifdef GCIV_PLAYTEST
                    const iv::Ped slot = protagonist_.ReservedPed();
                    GCIV_LOG("WorldSync: loading model 0x%08X for remote id=%u (loaded=%d local ped %p slot ped %p)", desiredModel,
                             rp.playerId, iv::HasModelLoaded(desiredModel) ? 1 : 0, IVHooks::Instance().PedAddress(localPed),
                             slot ? IVHooks::Instance().PedAddress(slot) : nullptr);
#endif
                }
                if (!iv::HasModelLoaded(desiredModel)) {
                    const int32_t timeoutMs = 8000;
                    if (static_cast<int32_t>(nowMs - rp.streamStartMs) > timeoutMs) {
                        Dc().modelTimeouts++;
                        GCIV_LOG("WorldSync: Remote model 0x%08X timed out (%ds) for id=%u '%s' -> temporary fallback (retry in 60s)",
                                 desiredModel, timeoutMs / 1000, rp.playerId, rp.username.c_str());
                        telem::EmitEvent(net, lx, ly, lz, "REM_MODEL_TO id=%u m=%08X", rp.playerId, desiredModel);
                        modelHold_.Release(desiredModel);
                        rp.streamingModel  = 0;
                        if (desiredModel == iv::Models::PLAYER_NIKO) {
                            protagonist_.Fail("player model stream timeout");
                            rp.fallbackToMp = false;
                        } else {
                            rp.fallbackToMp    = true;
                            rp.fallbackUntilMs = nowMs + 60000u;
                        }
                        rp.nextSpawnTryMs  = nowMs + 500;
                    }
                    continue;
                }
                iv::Ped ped = 0;
                const float spawnFeetZ = policy::PedVerticalSyncPolicy::CenterZToFeetZ(rp.state.posZ);
                if (distToState < 60.0f) {
                    iv::RequestCollisionAtPosn(rp.state.posX, rp.state.posY, rp.state.posZ);
                }
                const bool player = desiredModel == iv::Models::PLAYER_NIKO;
                if (player && exactHost) {
                    ped = protagonist_.Spawn(localPed, episode, rp.state.posX, rp.state.posY, rp.state.posZ);
                } else {
                    ped = SpawnNpc(rp, isHost, spawnFeetZ, lx, ly, lz);
                }
                if (isHost && multiplayerModel && desiredModel == realDesiredModel && iv::DoesCharExist(ped)) modelHold_.Keep(desiredModel);
                else modelHold_.Release(rp.streamingModel);
                rp.streamingModel = 0;
                if (player && !ped) continue; // next tick resolves the episode's safe proxy
                if (!iv::DoesCharExist(ped)) {
                    Dc().spawnFailures++;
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

                rp.ped = ped;
                rp.spawnedModel = desiredModel;
                if (!player) iv::SetCharDefaultComponentVariation(ped);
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
                if (!player) iv::SetCharAsMissionChar(ped);
                iv::SetCharInvincible(ped, true);
                iv::SetCharProofs(ped, true, true, true, true, true);
                iv::SetBlockingOfNonTemporaryEvents(ped, true);
                iv::SetCharKeepTask(ped, true);
                iv::SetCharNeverTargetted(ped, true);
                iv::SetCharWillFlyThroughWindscreen(ped, false);
                iv::SetCharDropsWeaponsWhenDead(ped, false);
                iv::SetCharCantBeDraggedOut(ped, true);
                iv::SetCharRelationshipGroup(ped, 0);
                iv::SetCharAccuracy(ped, 80u);
                iv::SetCharShootRate(ped, 100u);
                const bool pinColOnSpawn = (!isHost || distToState < 45.0f) && !cutsceneActive;
                if (pinColOnSpawn) {
                    iv::SetLoadCollisionForCharFlag(ped, true);
                }
                rp.loadCollisionActive = pinColOnSpawn;
                iv::SetCharCollision(ped, true);
                iv::SetCharCoordinatesNoOffset(ped, rp.state.posX, rp.state.posY, rp.state.posZ);
                WakePhysics(ped);

                if (player) {
                    // Reused players arrive frozen with their tasks cleared.
                    // Placement can cancel tasks, so seed idle only afterwards.
                    iv::TaskStandStill(ped, -1);
                    iv::SetCharVisible(ped, true);
                }
                rp.appliedProfileVer = 0;
                rp.lastWeapon        = 0;
                rp.lastTaskMs        = 0;
                rp.lastWalkTaskMs    = 0;
                rp.ragdollTaskMs     = 0;
                rp.ragdollGate.Reset();
                rp.unwantedRagdoll.Reset();
                rp.seatMissNet       = 0;
                rp.seatMissSinceMs   = 0;
                rp.relaxBlockedUntilMs = 0;
                rp.coverTaskMs       = 0;
                rp.lastCollisionRelaxed = false;
                rp.lastJumping       = false;
                rp.carEnterAnimStartMs = 0;
                rp.carEnterVehicle     = 0;
                rp.carEnterSeat        = -2;
                rp.carExitAnimStartMs  = 0;
                rp.lastClimbing        = false;
                rp.spawnMs             = (nowMs != 0) ? nowMs : 1u;
                rp.physicsWoken        = false;
                rp.lastVertSnapMs      = 0;
                rp.lastAmmoTopUpMs     = 0;
                rp.lastBulletShotMs    = 0;
                rp.lastAimMode         = policy::AimShootAnimPolicy::Mode::Idle;
                rp.lastAimX            = 0.0f;
                rp.lastAimY            = 0.0f;
                rp.lastAimZ            = 0.0f;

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

            // One-shot post-spawn physics wake once CLoadCollision clears bit 0x8
            if (policy::PedVerticalSyncPolicy::ShouldWakeSpawnPhysics(rp.spawnMs, rp.physicsWoken, nowMs)) {
                WakePhysics(rp.ped);
                rp.physicsWoken = true;
            }

            if (rp.spawnedModel == iv::Models::PLAYER_NIKO && policy::TimeDiffMs(nowMs, rp.spawnMs) >= 300) {
                studio.ApplyRemoteWardrobe(rp.ped, rp.playerId, episode, rp.appliedProfileVer);
            }

            // Dirty-checked custom character variations
            if (useProfile && rp.spawnedModel == realDesiredModel && rp.appliedProfileVer != profVer) {
                CharStudio::ApplyProfileToPed(rp.ped, *prof);
                rp.appliedProfileVer = profVer;
            }

            playerDamage_.Capture(rp, localPed, canPlay, nowMs, net);
            if (policy::RemoteAnimPolicy::HoldSeatOnly(rp.state.flags)) {
                rp.walkWatch.Reset();
                rp.ragdollTaskMs = 0;
                rp.ragdollGate.Reset();
                rp.unwantedRagdoll.Reset();
                ClearCarEnter(rp, false);
                rp.carExitAnimStartMs = 0;
                const auto car = FindTargetVehicle(rp.state, isHost);
                const auto seat = rp.state.seatIndex;
                if (car && !iv::DoesCharExist(MissionVehicleSeats::Occupant(car, seat)) &&
                    !(isHost && policy::MissionSeatPolicy::IsClaimed(
                        MissionVehicleSeats::Instance().Claims(car, nowMs), seat))) {
                    WarpIntoSeat(rp.ped, car, seat);
                }
                continue;
            }
            const bool hitReacting = rp.playerHitReactionEnd != 0 &&
                policy::TimeDiffMs(rp.playerHitReactionEnd, nowMs) > 0;
            if (hitReacting) rp.unwantedRagdoll.Reset();
            if (UpdateRagdoll(rp, nowMs, hitReacting) || hitReacting) {
                rp.walkWatch.Reset();
                continue;
            }

            // Weapon & ammo hygiene (sanitize via policy, showNow=true, re-equip if holstered, top up ammo)
            const uint32_t desiredRemWep = policy::IsValidGiveableWeapon(rp.state.weaponHash) ? rp.state.weaponHash : 0u;
            uint32_t curRemWep = 0;
            if (desiredRemWep != 0u) iv::GetCurrentCharWeapon(rp.ped, &curRemWep);
            if (desiredRemWep != rp.lastWeapon || (desiredRemWep != 0u && curRemWep != desiredRemWep)) {
                if (desiredRemWep == 0u) {
                    iv::SetCurrentCharWeapon(rp.ped, 0, true);
                } else {
                    if (!iv::HasCharGotWeapon(rp.ped, desiredRemWep)) {
                        iv::GiveWeaponToChar(rp.ped, desiredRemWep, 9999u, true);
                    }
                    iv::SetCurrentCharWeapon(rp.ped, desiredRemWep, true);
                }
                rp.lastWeapon = desiredRemWep;
            }
            const bool wantRemShoot = ((rp.state.flags & PF_SHOOTING) != 0) ||
                policy::AimShootAnimPolicy::IsShotLatched(rp.lastBulletShotMs, nowMs);
            const bool wantRemAim = ((rp.state.flags & PF_AIMING) != 0) || wantRemShoot;
            if (desiredRemWep != 0u && wantRemShoot && (nowMs - rp.lastAmmoTopUpMs) >= 5000u) {
                rp.lastAmmoTopUpMs = nowMs;
                iv::SetCharAmmo(rp.ped, desiredRemWep, 9999u);
            }

            const bool reloading = rp.reload.Tick(rp.ped, rp.state);
            if (reloading) rp.lastAimMode = policy::AimShootAnimPolicy::Mode::Idle;
            WalkWatch::Sample walk;
            if (!UpdateVehicle(rp, isHost, nowMs, desiredRemWep, wantRemAim, wantRemShoot) &&
                !LeavingVehicle(rp, nowMs)) {
                walk = UpdateOnFoot(rp, nowMs, dt, desiredRemWep,
                                    wantRemAim && !reloading, wantRemShoot && !reloading);
            }

            // Floating player nametag (within 80m) & dynamic collision-sector pin management
            float px = 0, py = 0, pz = 0;
            iv::GetCharCoordinates(rp.ped, &px, &py, &pz);
            float distToLocal = Math::Dist3D(lx, ly, lz, px, py, pz);
            const bool inAnyCar = iv::IsCharInAnyCar(rp.ped);
            if (rp.spawnedModel == iv::Models::PLAYER_NIKO &&
                !CheckWalk(rp, nowMs, canPlay && !inAnyCar, walk, px, py, distToLocal)) continue;
            {
                // Both roles pin the replica's ground: a Partner replica spawned during a cutscene
                // or after leaving a car was never pinned again and sank through unloaded ground.
                // The Partner keeps its pin at range (only the Host releases it past 60 m).
                if (!rp.loadCollisionActive && !cutsceneActive && !inAnyCar && distToLocal < 45.0f) {
                    iv::SetLoadCollisionForCharFlag(rp.ped, true);
                    rp.loadCollisionActive = true;
                    if (rp.spawnedModel == iv::Models::PLAYER_NIKO) WakePhysics(rp.ped);
                } else if (rp.loadCollisionActive &&
                           ((isHost && distToLocal > 60.0f) || cutsceneActive || inAnyCar)) {
                    iv::SetLoadCollisionForCharFlag(rp.ped, false);
                    rp.loadCollisionActive = false;
                }
            }

            // Close-range on-foot collision relax: stop remote peds shoving the
            // local player. Native call only on transitions; collision is always
            // restored when moving apart or when either player enters a vehicle.
            bool relaxCollision = !rp.acceptsPlayerDamage &&
                !policy::RemoteFallPolicy::RelaxBlocked(rp.relaxBlockedUntilMs, nowMs) && policy::CollisionAndDamageGuard::ShouldRelaxRemotePlayerCollision(
                distToLocal, (rp.state.flags & PF_IN_VEHICLE) != 0, iv::IsCharInAnyCar(localPed));
            if (relaxCollision != rp.lastCollisionRelaxed) {
                iv::SetCharCollision(rp.ped, !relaxCollision);
                rp.lastCollisionRelaxed = relaxCollision;
            }

            if (!cutsceneActive && distToLocal < 80.0f && distToLocal > 0.4f) {
                float sx = 0, sy = 0;
                if (iv::WorldToScreen(px, py, pz + 1.15f, sx, sy)) {
                    DrawFloatingNametag(sx, sy, rp.username, rp.isHost, distToLocal);
                }
            }
        }
        playerDamage_.PublishActors(localPed, players_, canPlay, nowMs,
            [this, isHost](uint32_t netId) { return LookupVehicle(netId, isHost); });
    }

private:
    PlayerDamageSync playerDamage_;
    RemoteProtagonist protagonist_;

    iv::Ped SpawnNpc(const RemotePlayer& rp, bool isHost, float spawnFeetZ, float lx, float ly, float lz) {
        if (!policy::RemoteProtagonistPolicy::CanCreateNpc(rp.streamingModel)) return 0;
        iv::Ped ped = 0;
        iv::CreateChar(4, rp.streamingModel, rp.state.posX, rp.state.posY, spawnFeetZ, &ped, true);
        if (!iv::DoesCharExist(ped) && !isHost && hooks_.freePedPoolSlot && hooks_.freePedPoolSlot()) {
            iv::CreateChar(4, rp.streamingModel, rp.state.posX, rp.state.posY, spawnFeetZ, &ped, true);
        }
        if (!iv::DoesCharExist(ped)) {
            // Fallback: spawn in local loaded area then immediately move to target coords
            const float localFeetZ = policy::PedVerticalSyncPolicy::CenterZToFeetZ(lz);
            iv::CreateChar(4, rp.streamingModel, lx + 1.5f, ly + 1.5f, localFeetZ, &ped, true);
            if (iv::DoesCharExist(ped)) {
                iv::SetCharCoordinatesNoOffset(ped, rp.state.posX, rp.state.posY, rp.state.posZ);
            }
        }
        return ped;
    }

    static bool WakePhysics(iv::Ped ped) {
        const bool waiting = IVHooks::Instance().ClearPedWaitingForCollision(ped);
        iv::FreezeCharPosition(ped, false);
        return waiting;
    }

    static bool LeavingVehicle(RemotePlayer& rp, uint32_t nowMs) {
        const bool player = rp.spawnedModel == iv::Models::PLAYER_NIKO;
        if (iv::IsCharInAnyCar(rp.ped)) {
            iv::Vehicle car = 0;
            iv::StoreCarCharIsInNoSave(rp.ped, &car);
            float speed = 0;
            if (iv::DoesVehicleExist(car)) iv::GetCarSpeed(car, &speed);
            if (policy::RemoteAnimPolicy::ShouldUseSmoothCarExit(
                    speed, rp.carExitAnimStartMs, nowMs, player)) {
                if (!rp.carExitAnimStartMs) {
                    rp.carExitAnimStartMs = nowMs ? nowMs : 1u;
                    iv::TaskLeaveAnyCar(rp.ped);
                }
                return true;
            }
            iv::WarpCharFromCarToCoord(rp.ped, rp.state.posX, rp.state.posY,
                policy::PedVerticalSyncPolicy::CenterZToFeetZ(rp.state.posZ));
        } else if (!rp.carExitAnimStartMs) {
            return false;
        }

        rp.carExitAnimStartMs = 0;
        if (player) {
            // WARP_CHAR_FROM_CAR_TO_COORD can leave CE waiting for collision
            // indefinitely. Even idle and aim need physics before the next task.
            WakePhysics(rp.ped);
            rp.lastWalkTaskMs = 0;
            rp.lastAimMode = policy::AimShootAnimPolicy::Mode::Idle;
            iv::TaskStandStill(rp.ped, -1);
        }
        return false;
    }

    bool CheckWalk(RemotePlayer& rp, uint32_t nowMs, bool canPlay, WalkWatch::Sample walk,
                   float x, float y, float distance) {
        // Network ticks can continue while the Partner has paused physics.
        if (!canPlay || (walk.moving && (iv::IsPauseMenuActive() || iv::IsPedRagdoll(rp.ped))))
            walk = {};
        const auto action = rp.walkWatch.Observe(nowMs, rp.lastStateMs, rp.state, walk, x, y, distance);
        if (action == WalkWatch::Action::Wake) {
            // Rebuild the on-foot task even when the collision bit was
            // clear. Reissuing the old goal alone can leave a blocked ped
            // pushing against the same obstacle until the fallback.
            const auto target = SamplePose(rp, nowMs);
            const bool move = WalkWatch::NeedsReposition(target.posX - x, target.posY - y);
            iv::ClearCharTasksImmediately(rp.ped);
            if (move) {
                iv::SetCharCoordinatesNoOffset(rp.ped, target.posX, target.posY, target.posZ);
                iv::SetCharHeading(rp.ped, target.heading);
            }
            const bool waiting = WakePhysics(rp.ped);
            iv::SetCharKeepTask(rp.ped, true);
            rp.lastWalkTaskMs = 0;
            UpdateWalk(rp, nowMs, target, std::hypot(rp.state.velX, rp.state.velY), 0, 0);
            float z = 0;
            iv::GetCharCoordinates(rp.ped, &x, &y, &z);
            rp.walkWatch.Rebase(x, y);
            GCIV_LOG("RemoteProtagonist: retry walk ped=%d waitingForCollision=%d moved=%d", rp.ped, waiting, move);
        } else if (action == WalkWatch::Action::Fallback) {
            protagonist_.Fail("not animating");
            DestroyVisuals(rp); // parks the player, next tick selects the episode proxy
            return false;
        }
        return true;
    }

    static ext::RemotePlayerPose SamplePose(RemotePlayer& rp, uint32_t nowMs) {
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
        return target;
    }

    static WalkWatch::Sample UpdateOnFoot(RemotePlayer& rp, uint32_t nowMs, float dt,
                                         uint32_t desiredRemWep, bool wantRemAim, bool wantRemShoot) {
        const auto target = SamplePose(rp, nowMs);
        float cx = 0, cy = 0, cz = 0, ch = 0;
        iv::GetCharCoordinates(rp.ped, &cx, &cy, &cz);
        iv::GetCharHeading(rp.ped, &ch);
        float d = Math::Dist3D(cx, cy, cz, target.posX, target.posY, target.posZ);
        float dz = std::fabs(cz - target.posZ);
        float speed = std::sqrt(rp.state.velX * rp.state.velX + rp.state.velY * rp.state.velY);
        if (!policy::RemoteCatchupPolicy::Stopped(speed)) rp.lastMovingMs = nowMs;
        using ASP = policy::AimShootAnimPolicy;
        const auto wantAimMode = ASP::DesiredMode(false, wantRemAim, wantRemShoot, desiredRemWep);
        const bool gunCombat   = (wantAimMode != ASP::Mode::Idle);
        bool meleeCombat = (rp.state.flags & PF_MELEE) != 0;
        bool combatStance = gunCombat || meleeCombat;
        bool inAir = (rp.state.flags & PF_JUMPING) != 0;

        const bool climbingNow = policy::RemoteAnimPolicy::IsClimbing(
            rp.state.flags, rp.state.velZ, speed);
        if (climbingNow && !rp.lastClimbing) {
            iv::TaskClimb(rp.ped, true);
            rp.lastWalkTaskMs = 0;
            rp.lastAimMode = ASP::Mode::Idle;
        } else if (inAir && !rp.lastJumping && !climbingNow && !combatStance) {
            iv::TaskJump(rp.ped, false);
            rp.lastWalkTaskMs = 0;
        }
        rp.lastJumping = inAir;
        rp.lastClimbing = climbingNow;
        if (climbingNow && d < 7.5f) return {};

        if (UpdateCover(rp, nowMs, target, speed, combatStance)) return {};

        // A coordinate write cancels locomotion. Invalidate the task cache
        // and continue to task dispatch even on a vertical-only correction.
        const bool lift = !inAir && policy::RemoteFallPolicy::IsSunk(cz, target.posZ) &&
            policy::PedVerticalSyncPolicy::CanApplyVerticalSnap(rp.lastVertSnapMs, nowMs);
        const bool snap = policy::ShouldTeleportSnap(cx - target.posX, cy - target.posY,
            cz - target.posZ, rp.poses.teleportSnapDist) ||
            d > policy::RemoteCatchupPolicy::SnapDistance(speed) || dz > 2.5f;
        if (snap) {
            ++rp.snapCount;
            rp.lastSnapDist = d;
        }
        if (lift || snap) {
            if (lift) {
                rp.lastVertSnapMs = nowMs ? nowMs : 1u;
                rp.relaxBlockedUntilMs = nowMs + policy::RemoteFallPolicy::kRelaxBlockMs;
            }
            iv::SetCharCoordinatesNoOffset(rp.ped, snap ? target.posX : cx, snap ? target.posY : cy, target.posZ);
            if (rp.spawnedModel == iv::Models::PLAYER_NIKO) WakePhysics(rp.ped);
            if (snap) iv::SetCharHeading(rp.ped, target.heading);
            d = snap ? 0.0f : std::hypot(cx - target.posX, cy - target.posY);
            rp.lastWalkTaskMs = 0;
            rp.lastAimMode = ASP::Mode::Idle;
        } else if ((inAir && dz > 0.45f) || (gunCombat && d > 3.2f)) {
            float a = 1.0f - std::exp((inAir ? -18.0f : -10.0f) * dt);
            iv::SetCharCoordinatesNoOffset(rp.ped,
                                           Math::Lerp(cx, target.posX, a),
                                           Math::Lerp(cy, target.posY, a),
                                           Math::Lerp(cz, target.posZ, a));
            if (!gunCombat) {
                iv::SetCharHeading(rp.ped, Math::LerpAngleDeg(ch, target.heading, a));
            }
        } else if (!gunCombat && speed <= 0.35f && d <= 0.65f) {
            // Standing still (idle): gently settle heading without breaking aim/idle stance
            float hd = target.heading - ch;
            while (hd > 180.0f) hd -= 360.0f;
            while (hd < -180.0f) hd += 360.0f;
            if (std::fabs(hd) > 12.0f) {
                float a = 1.0f - std::exp(-8.0f * dt);
                iv::SetCharHeading(rp.ped, Math::LerpAngleDeg(ch, target.heading, a));
            }
        }

        // Ducking & combat/locomotion tasks (throttled so aim/shoot/walk cycles NEVER restart)
        bool wantDuck = policy::ShouldRemotePedDuck(rp.state.flags);
        if (iv::IsCharDucking(rp.ped) != wantDuck) {
            iv::SetCharDucking(rp.ped, wantDuck);
        }

        float ax = rp.state.aimX, ay = rp.state.aimY, az = rp.state.aimZ;
        ASP::SanitizeAimPoint(cx, cy, cz, target.heading, ax, ay, az);
        int32_t aimSt = 7;
        if (rp.lastAimMode == ASP::Mode::Shoot) {
            iv::GetScriptTaskStatus(rp.ped, 0x24u, &aimSt);
        } else if (rp.lastAimMode == ASP::Mode::Aim) {
            iv::GetScriptTaskStatus(rp.ped, 0x23u, &aimSt);
        }
        const bool aimTaskDone = (aimSt != 0 && aimSt != 1);
        const bool aimShifted  = ASP::AimDirectionShifted(cx, cy, cz, rp.lastAimX, rp.lastAimY, rp.lastAimZ, ax, ay, az);
        const auto aimAct = ASP::Decide(rp.lastAimMode, wantAimMode, aimTaskDone, rp.lastTaskMs, nowMs, aimShifted);

        if (gunCombat) {
            // The aim task holds the pose but never walks: move the copy along with the player.
            if (!snap && !inAir && d <= 3.2f) CarryCopy(rp, nowMs, target, speed, cx, cy);
            if (aimAct == ASP::Action::IssueShoot) {
                rp.lastTaskMs     = (nowMs != 0u) ? nowMs : 1u;
                rp.lastWalkTaskMs = 0;
                rp.lastAimMode    = ASP::Mode::Shoot;
                rp.lastAimX = ax; rp.lastAimY = ay; rp.lastAimZ = az;
                iv::TaskShootAtCoord(rp.ped, ax, ay, az, ASP::kShootDurationMs, ASP::kShootModeFullAuto);
            } else if (aimAct == ASP::Action::IssueAim) {
                rp.lastTaskMs     = (nowMs != 0u) ? nowMs : 1u;
                rp.lastWalkTaskMs = 0;
                rp.lastAimMode    = ASP::Mode::Aim;
                rp.lastAimX = ax; rp.lastAimY = ay; rp.lastAimZ = az;
                iv::TaskAimGunAtCoord(rp.ped, ax, ay, az, ASP::kAimDurationMs);
            }
        } else {
            if (aimAct == ASP::Action::ClearToIdle) {
                rp.lastAimMode = ASP::Mode::Idle;
            }
            if (meleeCombat) {
                if (nowMs - rp.lastTaskMs >= 900u) {
                    rp.lastTaskMs = nowMs;
                    rp.lastWalkTaskMs = 0;
                    std::vector<iv::Ped> nearPeds;
                    if (rp.state.flags & PF_MELEE_TARGET) iv::GetAllPedHandles(nearPeds);
                    iv::Ped bestTarget = 0;
                    float bestDist = 1.35f;
                    for (iv::Ped cand : nearPeds) {
                        if (cand == rp.ped || iv::IsCharDead(cand) || iv::IsCharInAnyCar(cand)) continue;
                        float tx = 0, ty = 0, tz = 0;
                        iv::GetCharCoordinates(cand, &tx, &ty, &tz);
                        float td = Math::Dist3D(rp.state.aimX, rp.state.aimY, rp.state.aimZ, tx, ty, tz);
                        if (td < bestDist && policy::RemoteAnimPolicy::IsMeleeTarget(
                                rp.state.flags, Math::Dist3D(cx, cy, cz, tx, ty, tz), td)) {
                            bestDist = td;
                            bestTarget = cand;
                        }
                    }
                    if (bestTarget != 0) {
                        iv::TaskCombat(rp.ped, bestTarget);
                    } else {
                        iv::TaskTurnCharToFaceCoord(rp.ped, ax, ay, az);
                    }
                }
            } else if (!climbingNow) {
                using Anim = policy::RemoteAnimPolicy;
                const bool settles = policy::RemoteCatchupPolicy::Settles(speed, d, nowMs - rp.lastMovingMs);
                if (!snap && (inAir || settles)) CarryCopy(rp, nowMs, target, speed, cx, cy);
                const auto task = Anim::SelectFootTask(rp.spawnedModel == iv::Models::PLAYER_NIKO,
                    rp.state.flags, speed, settles ? 0.0f : d, lift || snap, rp.lastWalkTaskMs || aimAct == ASP::Action::ClearToIdle);
                if (task == Anim::FootTask::Walk) {
                    UpdateWalk(rp, nowMs, target, speed, d, dt);
                    return {true, cx, cy};
                }
                SetMoveMult(rp, 1.0f);
                if (task == Anim::FootTask::Stand) iv::TaskStandStill(rp.ped, -1);
                if (task == Anim::FootTask::Clear) iv::ClearCharTasks(rp.ped);
                rp.lastWalkTaskMs = 0;
            }
        }
        return {};
    }

    static void UpdateWalk(RemotePlayer& rp, uint32_t nowMs, const ext::RemotePlayerPose& target,
                           float speed, float d, float dt) {
        using Catchup = policy::RemoteCatchupPolicy;
        if (rp.lastWalkTaskMs != 0) rp.walkStartMs = 0;
        else if (rp.walkStartMs == 0) rp.walkStartMs = nowMs ? nowMs : 1u;
        if (Catchup::WaitForGait(rp.lastWalkTaskMs == 0, speed, d, nowMs - rp.walkStartMs)) return;
        const uint32_t moveMode = Catchup::Gait((rp.state.flags & PF_ON_FOOT_SPRINT) != 0,
            (rp.state.flags & PF_ON_FOOT_RUN) != 0, speed, d,
            rp.lastWalkTaskMs ? rp.lastWalkMode : 0u, nowMs - rp.lastWalkTaskMs);
        float lead = (speed > 0.35f) ? 1.1f : 0.0f;
        float gx = target.posX + rp.state.velX * lead;
        float gy = target.posY + rp.state.velY * lead;
        float gz = target.posZ;
        float px = 0, py = 0, pz = 0;
        iv::GetCharCoordinates(rp.ped, &px, &py, &pz);
        SetMoveMult(rp, Catchup::SpeedMultiplier(
            Catchup::AlongError(px, py, target.posX, target.posY, rp.state.velX, rp.state.velY), speed));
        const bool needTask = Catchup::NeedsRetask(rp.lastWalkTaskMs == 0, moveMode != rp.lastWalkMode,
            nowMs - rp.lastWalkTaskMs, rp.lastWalkGoalX - px, rp.lastWalkGoalY - py, gx - px, gy - py);
        if (speed > 1.0f) {
            const float course = std::atan2(-rp.state.velX, rp.state.velY) * 57.29578f;
            float h = 0;
            iv::GetCharHeading(rp.ped, &h);
            float turn = std::fmod(course - h + 540.0f, 360.0f) - 180.0f;
            if (std::fabs(turn) > Catchup::kTurnDeg) {
                iv::SetCharHeading(rp.ped, Math::LerpAngleDeg(h, course, 1.0f - std::exp(-Catchup::kTurnRate * dt)));
            }
        }
        CarryCopy(rp, nowMs, target, speed, px, py);
        if (needTask) {
            ++rp.walkOrders;
            rp.lastWalkTaskMs = nowMs;
            rp.lastWalkMode   = moveMode;
            rp.lastWalkGoalX  = gx;
            rp.lastWalkGoalY  = gy;
            rp.lastWalkGoalZ  = gz;
            iv::TaskGoStraightToCoord(rp.ped, gx, gy, gz, moveMode, 3200u);
        }
    }

    // Moves the copy with the player whatever its own animation does (see CarryVelocity).
    static void CarryCopy(RemotePlayer& rp, uint32_t nowMs, const ext::RemotePlayerPose& target, float speed,
                          float x, float y) {
        using Catchup = policy::RemoteCatchupPolicy;
        const float ex = target.posX - x, ey = target.posY - y;
        float vx = 0, vy = 0, vz = 0, nx = 0, ny = 0;
        if (Catchup::SettleVelocity(speed, ex, ey, nowMs - rp.lastMovingMs, nx, ny) ||
            Catchup::CarryVelocity(rp.state.velX, rp.state.velY, ex, ey, nx, ny)) {
            iv::GetCharVelocity(rp.ped, &vx, &vy, &vz);
            iv::SetCharVelocity(rp.ped, nx, ny, vz);
        }
    }

    static void SetMoveMult(RemotePlayer& rp, float mult) {
        if (!policy::RemoteCatchupPolicy::ShouldApply(rp.moveMult, mult) && !(mult == 1.0f && rp.moveMult != 1.0f)) return;
        rp.moveMult = mult;
        iv::SetCharMoveAnimSpeedMultiplier(rp.ped, mult);
    }

    static bool UpdateRagdoll(RemotePlayer& rp, uint32_t nowMs, bool hitReacting) {
        const uint32_t f = rp.state.flags;
        // The sender's ragdoll flag is debounced, capped per fall and rate-limited so a long or
        // flickering flag cannot loop fall / get-up on the replica.
        const bool hold = (f & PF_IN_VEHICLE) == 0 &&
            rp.ragdollGate.Update((f & PF_DEAD) != 0, (f & PF_RAGDOLL) != 0, nowMs);
        if ((f & PF_IN_VEHICLE) != 0) rp.ragdollGate.Reset();
        if (!hold) {
            rp.ragdollTaskMs = 0;
            const bool allowRagdoll = hitReacting || (f & (PF_IN_VEHICLE | PF_RAGDOLL | PF_DEAD)) != 0 ||
                iv::IsCharInAnyCar(rp.ped);
            if (rp.unwantedRagdoll.Update(iv::IsPedRagdoll(rp.ped), allowRagdoll, nowMs)) {
                const auto target = SamplePose(rp, nowMs);
                iv::ClearCharTasksImmediately(rp.ped);
                iv::SetCharCoordinatesNoOffset(rp.ped, target.posX, target.posY, target.posZ);
                iv::SetCharHeading(rp.ped, target.heading);
                WakePhysics(rp.ped);
                rp.lastWalkTaskMs = 0;
                rp.coverTaskMs = 0;
                rp.lastAimMode = policy::AimShootAnimPolicy::Mode::Idle;
            }
            return false;
        }
        rp.unwantedRagdoll.Reset();

        if (rp.ragdollTaskMs == 0) {
            ClearCarEnter(rp, false);
            rp.carExitAnimStartMs = 0;
            iv::ClearCharTasks(rp.ped);
            if (iv::IsCharInAnyCar(rp.ped)) {
                iv::WarpCharFromCarToCoord(rp.ped, rp.state.posX, rp.state.posY,
                    policy::PedVerticalSyncPolicy::CenterZToFeetZ(rp.state.posZ));
            }
            rp.lastWalkTaskMs = 0;
            rp.coverTaskMs = 0;
            rp.lastAimMode = policy::AimShootAnimPolicy::Mode::Idle;
            iv::SwitchPedToRagdoll(rp.ped, 650u);
            rp.ragdollTaskMs = nowMs ? nowMs : 1u;
        } else if (!iv::IsPedRagdoll(rp.ped) && nowMs - rp.ragdollTaskMs >= 650u) {
            iv::SwitchPedToRagdoll(rp.ped, 650u);
            rp.ragdollTaskMs = nowMs ? nowMs : 1u;
        }
        return true;
    }

    static bool UpdateCover(RemotePlayer& rp, uint32_t nowMs, const ext::RemotePlayerPose& target,
                            float speed, bool attacking) {
        if (!policy::RemoteAnimPolicy::ShouldUseCoverTask(rp.state.flags, attacking, speed)) {
            if (rp.coverTaskMs != 0) {
                iv::ClearCharTasks(rp.ped);
                rp.coverTaskMs = 0;
            }
            return false;
        }
        if (rp.coverTaskMs == 0 || (!iv::IsPedInCover(rp.ped) && nowMs - rp.coverTaskMs >= 800u)) {
            iv::TaskPutCharIntoCover(rp.ped, target.posX, target.posY, target.posZ, 1500u);
            rp.coverTaskMs = nowMs ? nowMs : 1u;
            rp.lastWalkTaskMs = 0;
            rp.lastAimMode = policy::AimShootAnimPolicy::Mode::Idle;
        }
        // No cover found for the copy: at least the same height as the player, crouched or upright.
        const bool low = (rp.state.flags & policy::PF_LOW_COVER) != 0;
        if (!iv::IsPedInCover(rp.ped) && iv::IsCharDucking(rp.ped) != low) iv::SetCharDucking(rp.ped, low);
        return true;
    }

    bool UpdateVehicle(RemotePlayer& rp, bool isHost, uint32_t nowMs,
                       uint32_t weapon, bool wantAim, bool wantShoot) {
        const int8_t seat = rp.state.seatIndex;
        const iv::Vehicle v = FindTargetVehicle(rp.state, isHost);
        if (policy::RemoteAnimPolicy::ShouldCancelCarEnter(rp.carEnterVehicle, rp.carEnterSeat, v, seat)) {
            ClearCarEnter(rp, true);
        }
        if (v == 0) {
            if (policy::CarEntryPolicy::WantsCar(rp.state.flags)) {
                if (rp.seatMissSinceMs == 0) rp.seatMissSinceMs = nowMs ? nowMs : 1u;
                if (rp.state.vehNetId != rp.seatMissNet &&
                    policy::TimeDiffMs(nowMs, rp.seatMissSinceMs) >= 1500) {
                    rp.seatMissNet = rp.state.vehNetId;
                    GCIV_LOG("RemoteSeat: id=%u wants car net=%u seat=%d, which this screen does not have",
                             rp.playerId, rp.state.vehNetId, seat);
                }
            } else {
                rp.seatMissSinceMs = 0;
            }
            if (policy::CarEntryPolicy::WaitingForVehicle(rp.state.flags, rp.state.vehNetId)) {
                ClearCarEnter(rp, false);
                rp.carExitAnimStartMs = 0;
                rp.lastWalkTaskMs = 0;
                rp.coverTaskMs = 0;
                rp.lastAimMode = policy::AimShootAnimPolicy::Mode::Idle;
                const auto target = SamplePose(rp, nowMs);
                iv::SetCharCoordinatesNoOffset(rp.ped, target.posX, target.posY, target.posZ);
                iv::SetCharHeading(rp.ped, target.heading);
                return true;
            }
            return false;
        }
        rp.seatMissNet = 0;
        rp.seatMissSinceMs = 0;

        if (rp.carExitAnimStartMs != 0) {
            iv::ClearCharTasks(rp.ped);
            rp.carExitAnimStartMs = 0;
        }
        rp.lastWalkTaskMs = 0;

        const iv::Ped occupant = MissionVehicleSeats::Occupant(v, seat);
        const uint16_t claims = isHost ? MissionVehicleSeats::Instance().Claims(v, nowMs) : 0;
        const bool blocked = (iv::DoesCharExist(occupant) && occupant != rp.ped) ||
                             policy::MissionSeatPolicy::IsClaimed(claims, seat);

        if (iv::IsCharInCar(rp.ped, v)) {
            ClearCarEnter(rp, false);
            if (!blocked) {
                if (occupant != rp.ped) WarpIntoSeat(rp.ped, v, seat);
                UpdateDriveBy(rp, nowMs, weapon, wantAim, wantShoot);
            }
            return true;
        }
        const bool entryOnly = policy::CarEntryPolicy::EntryOnly(rp.state.flags);
        if (blocked && entryOnly) return false;  // e.g. a jack: wait for the real seat
        if (blocked) {
            if (rp.seatBlockNet != rp.state.vehNetId) {
                rp.seatBlockNet = rp.state.vehNetId;
                GCIV_LOG("RemoteSeat: id=%u seat %d of car net=%u is taken here (occupant=%d)",
                         rp.playerId, seat, rp.state.vehNetId, occupant);
            }
            ClearCarEnter(rp, true);
            return true;
        }
        rp.seatBlockNet = 0;

        float px = 0, py = 0, pz = 0, vx = 0, vy = 0, vz = 0, carSpeed = 0;
        iv::GetCharCoordinates(rp.ped, &px, &py, &pz);
        iv::GetCarCoordinates(v, &vx, &vy, &vz);
        iv::GetCarSpeed(v, &carSpeed);
        const float distance = Math::Dist3D(px, py, pz, vx, vy, vz);
        const bool smooth = !iv::IsCharInAnyCar(rp.ped) && policy::RemoteAnimPolicy::ShouldUseSmoothCarEnter(
            distance, carSpeed, rp.carEnterAnimStartMs, nowMs, rp.spawnedModel == iv::Models::PLAYER_NIKO);
        if (!smooth && entryOnly) return rp.carEnterAnimStartMs != 0;  // never warp on an early entry
        if (!smooth) {
            ClearCarEnter(rp, true);
            WarpIntoSeat(rp.ped, v, seat);
        } else if (rp.carEnterAnimStartMs == 0) {
            rp.carEnterAnimStartMs = nowMs != 0u ? nowMs : 1u;
            rp.carEnterVehicle = v;
            rp.carEnterSeat = seat;
            if (seat == -1) {
                iv::TaskEnterCarAsDriver(rp.ped, v, 3000u);
            } else {
                iv::TaskEnterCarAsPassenger(rp.ped, v, 3000u, static_cast<uint32_t>(seat));
            }
        }
        return true;
    }

    iv::Vehicle FindTargetVehicle(const PlayerStatePayload& state, bool isHost) const {
        const int8_t seat = state.seatIndex;
        if (!policy::CarEntryPolicy::WantsCar(state.flags) ||
            !policy::VehiclePedSeatPolicy::IsValidVehicleSeat(state.vehNetId, seat)) {
            return 0;
        }
        const iv::Vehicle v = LookupVehicle(state.vehNetId, isHost);
        if (!iv::DoesVehicleExist(v)) return 0;
        if (seat == -1) return v;

        uint32_t maxPassengers = 0;
        iv::GetMaximumNumberOfPassengers(v, &maxPassengers);
        return static_cast<uint32_t>(seat) < maxPassengers ? v : 0;
    }

    static void WarpIntoSeat(iv::Ped ped, iv::Vehicle v, int8_t seat) {
        if (seat == -1) {
            iv::WarpCharIntoCar(ped, v);
        } else {
            iv::WarpCharIntoCarAsPassenger(ped, v, static_cast<uint32_t>(seat));
        }
    }

    static void UpdateDriveBy(RemotePlayer& rp, uint32_t nowMs, uint32_t weapon,
                              bool wantAim, bool wantShoot) {
        using ASP = policy::AimShootAnimPolicy;
        const auto wantMode = ASP::DesiredMode(true, wantAim, wantShoot, weapon);
        float px = 0, py = 0, pz = 0;
        iv::GetCharCoordinates(rp.ped, &px, &py, &pz);
        float ax = rp.state.aimX, ay = rp.state.aimY, az = rp.state.aimZ;
        ASP::SanitizeAimPoint(px, py, pz, rp.state.heading, ax, ay, az);
        int32_t st = 7;
        if (rp.lastAimMode == ASP::Mode::DriveByAim || rp.lastAimMode == ASP::Mode::DriveByShoot) {
            iv::GetScriptTaskStatus(rp.ped, 0x34u, &st);
        }
        const bool taskDone = (st != 0 && st != 1);
        const bool shifted  = ASP::AimDirectionShifted(px, py, pz, rp.lastAimX, rp.lastAimY, rp.lastAimZ, ax, ay, az);
        const auto act = ASP::Decide(rp.lastAimMode, wantMode, taskDone, rp.lastTaskMs, nowMs, shifted);
        if (act == ASP::Action::IssueDriveByShoot) {
            iv::TaskDriveBy(rp.ped, 0, 0, ax, ay, az, 150.0f, 8u, true, ASP::kDriveByFireRateShot);
            rp.lastTaskMs  = (nowMs != 0u) ? nowMs : 1u;
            rp.lastAimMode = ASP::Mode::DriveByShoot;
            rp.lastAimX = ax; rp.lastAimY = ay; rp.lastAimZ = az;
        } else if (act == ASP::Action::IssueDriveByAim) {
            iv::TaskDriveBy(rp.ped, 0, 0, ax, ay, az, 150.0f, 8u, true, ASP::kDriveByFireRateAim);
            rp.lastTaskMs  = (nowMs != 0u) ? nowMs : 1u;
            rp.lastAimMode = ASP::Mode::DriveByAim;
            rp.lastAimX = ax; rp.lastAimY = ay; rp.lastAimZ = az;
        } else if (act == ASP::Action::ClearToIdle) {
            iv::ClearCharTasks(rp.ped); // safe in vehicle, keeps ped seated
            rp.lastAimMode = ASP::Mode::Idle;
        }
    }

    static void ClearCarEnter(RemotePlayer& rp, bool cancelTask) {
        if (cancelTask && rp.carEnterVehicle != 0) iv::ClearCharTasks(rp.ped);
        rp.carEnterAnimStartMs = 0;
        rp.carEnterVehicle = 0;
        rp.carEnterSeat = -2;
    }

    iv::Vehicle LookupVehicle(uint32_t netId, bool isHost) const {
        if (!hooks_.getLocalVehicleByNetId) return 0;
        return hooks_.getLocalVehicleByNetId(netId, isHost);
    }

    telem::DeepCounters& Dc() {
        return hooks_.deepCounters ? *hooks_.deepCounters : fallbackCounters_;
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

    Hooks hooks_;
    AvatarModelHold modelHold_;
    telem::DeepCounters fallbackCounters_{};
    uint32_t hostPlayerId_ = 0;
    std::unordered_map<uint32_t, RemotePlayer> players_;
};

} // namespace gciv
