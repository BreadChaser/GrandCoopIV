#pragma once

// Remote-player replication: spawn / interpolate / animate Partner avatars,
// manage their blips and floating nametags, and clean their visuals up. Owned
// by WorldSync, which injects the few cross-cutting lookups it needs.

#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"
#include "char_studio.hpp"
#include "deep_telemetry.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "world_env_helpers.hpp"
#include "world_sync_ext.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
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
    uint32_t           carEnterAnimStartMs = 0;
    uint32_t           carExitAnimStartMs  = 0;
    bool               lastClimbing        = false;
};

class RemotePlayerSync {
public:
    struct Hooks {
        std::function<iv::Vehicle(uint32_t netId, bool isHost)> getLocalVehicleByNetId;
        std::function<bool()> cutsceneActive;
        telem::DeepCounters* deepCounters = nullptr;
    };

    void Configure(Hooks hooks) { hooks_ = std::move(hooks); }

    std::unordered_map<uint32_t, RemotePlayer>& Players() { return players_; }
    const std::unordered_map<uint32_t, RemotePlayer>& Players() const { return players_; }

    const RemotePlayer* GetHost() const {
        for (const auto& kv : players_) {
            if (kv.second.isHost) return &kv.second;
        }
        return nullptr;
    }

    void DestroyVisuals(RemotePlayer& rp) {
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

    void Cleanup() {
        for (auto& kv : players_) {
            DestroyVisuals(kv.second);
        }
        players_.clear();
    }

    // --- Remote Player Spawning, Smooth Interpolation & Nametags ---
    void Update(uint32_t nowMs, float dt, iv::Ped localPed, CharStudio& studio,
                NetClient& net, bool isHost) {
        const bool cutsceneActive = hooks_.cutsceneActive ? hooks_.cutsceneActive() : false;
        float lx = 0, ly = 0, lz = 0;
        iv::GetCharCoordinates(localPed, &lx, &ly, &lz);

        // Evict any ghost remote player whose PlayerLeave packet was dropped while paused/loading
        if (!cutsceneActive) {
            for (auto it = players_.begin(); it != players_.end(); ) {
                RemotePlayer& rp = it->second;
                if (rp.hasState && nowMs > rp.lastStateMs && (nowMs - rp.lastStateMs) > 25000) {
                    GCIV_LOG("WorldSync: Evicting stale ghost remote id=%u '%s' (no state for %ums)",
                             rp.playerId, rp.username.c_str(), nowMs - rp.lastStateMs);
                    DestroyVisuals(rp);
                    it = players_.erase(it);
                } else {
                    ++it;
                }
            }
        }

        for (auto& kv : players_) {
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
                        Dc().modelTimeouts++;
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
                rp.carEnterAnimStartMs = 0;
                rp.carExitAnimStartMs  = 0;
                rp.lastClimbing        = false;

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
                iv::Vehicle v = LookupVehicle(rp.state.vehNetId, isHost);
                if (iv::DoesVehicleExist(v)) {
                    seatedInSyncedVeh = true;
                    if (!iv::IsCharInCar(rp.ped, v)) {
                        float px = 0, py = 0, pz = 0, vx = 0, vy = 0, vz = 0;
                        iv::GetCharCoordinates(rp.ped, &px, &py, &pz);
                        iv::GetCarCoordinates(v, &vx, &vy, &vz);
                        float pedToCar = Math::Dist3D(px, py, pz, vx, vy, vz);
                        float carSpd = 0.0f;
                        iv::GetCarSpeed(v, &carSpd);
                        if (policy::RemoteAnimPolicy::ShouldUseSmoothCarEnter(
                                pedToCar, carSpd, rp.carEnterAnimStartMs, nowMs)) {
                            if (rp.carEnterAnimStartMs == 0) {
                                rp.carEnterAnimStartMs = nowMs;
                                if (rp.state.seatIndex < 0) {
                                    iv::TaskEnterCarAsDriver(rp.ped, v, 3000u);
                                } else {
                                    iv::TaskEnterCarAsPassenger(rp.ped, v, 3000u,
                                        static_cast<uint32_t>(rp.state.seatIndex));
                                }
                            }
                            // Let the natural enter animation play; do not warp yet.
                        } else {
                            rp.carEnterAnimStartMs = 0;
                            if (rp.state.seatIndex < 0) {
                                iv::WarpCharIntoCar(rp.ped, v);
                            } else {
                                iv::WarpCharIntoCarAsPassenger(rp.ped, v,
                                    static_cast<uint32_t>(rp.state.seatIndex));
                            }
                        }
                    } else {
                        // Seated: clear pending enter/exit animation timers.
                        rp.carEnterAnimStartMs = 0;
                        rp.carExitAnimStartMs  = 0;
                    }
                }
            }

            if (!seatedInSyncedVeh) {
                rp.carEnterAnimStartMs = 0;
                bool smoothCarExit = false;
                if (iv::IsCharInAnyCar(rp.ped)) {
                    iv::Vehicle curV = 0;
                    iv::StoreCarCharIsInNoSave(rp.ped, &curV);
                    float carSpd = 0.0f;
                    if (iv::DoesVehicleExist(curV)) iv::GetCarSpeed(curV, &carSpd);
                    if (policy::RemoteAnimPolicy::ShouldUseSmoothCarExit(
                            carSpd, rp.carExitAnimStartMs, nowMs)) {
                        if (rp.carExitAnimStartMs == 0) {
                            rp.carExitAnimStartMs = nowMs;
                            iv::TaskLeaveAnyCar(rp.ped);
                        }
                        smoothCarExit = true;
                    } else {
                        rp.carExitAnimStartMs = 0;
                        iv::WarpCharFromCarToCoord(rp.ped, rp.state.posX, rp.state.posY, rp.state.posZ);
                    }
                } else {
                    rp.carExitAnimStartMs = 0;
                }

                if (!smoothCarExit) {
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
                    // Rising-edge climb trigger: replay a ledge/obstacle climb once so the
                    // remote ped's animation matches the Host, without spamming TaskClimb.
                    bool climbingNow = (!inAir && rp.state.velZ >= 1.3f && speed <= 2.6f);
                    if (!combatStance && policy::RemoteAnimPolicy::ShouldTriggerClimb(
                            rp.state.velZ, speed, inAir, rp.lastClimbing)) {
                        iv::TaskClimb(rp.ped, true);
                    }
                    rp.lastClimbing = climbingNow;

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
                    bool wantDuck = policy::ShouldRemotePedDuck(rp.state.flags);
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

            if (!cutsceneActive && distToLocal < 80.0f && distToLocal > 0.4f) {
                float sx = 0, sy = 0;
                if (iv::WorldToScreen(px, py, pz + 1.15f, sx, sy)) {
                    DrawFloatingNametag(sx, sy, rp.username, rp.isHost, distToLocal);
                }
            }
        }
    }

private:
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
    telem::DeepCounters fallbackCounters_{};
    std::unordered_map<uint32_t, RemotePlayer> players_;
};

} // namespace gciv
