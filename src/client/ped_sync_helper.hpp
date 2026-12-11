#pragma once

// Synced mission/combat ped subsystem, extracted from world_sync.hpp so both
// stay reviewable: Host-side ped scanning/batching plus Partner-side synced
// ped spawning, interpolation, damage relay and cleanup.
// No dependency on world_sync.hpp (no circular include): every cross-subsystem
// action is injected via small callbacks in Hooks.

#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"
#include "deep_telemetry.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "world_env_helpers.hpp"
#include "world_sync_ext.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gciv {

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

class PedSyncHelper {
public:
    struct Hooks {
        std::function<uint32_t()> allocNetId;
        std::function<void(std::vector<policy::EntityPriorityRanker::PlayerAnchor>&)> collectAnchors;
        std::function<void(std::unordered_set<iv::Ped>&)> collectRemotePeds;
        std::function<uint32_t(iv::Vehicle)> netIdForHostVehHandle;
        std::function<iv::Vehicle(uint32_t)> vehicleByNetId;
        telem::DeepCounters* deepCounters = nullptr;
    };

    void Configure(Hooks hooks) { hooks_ = std::move(hooks); }

    // --- Incoming PedBatch (Partner side) ---
    void OnPedBatch(const PedBatchPayload& batch, bool isHost, uint32_t nowMs,
                    bool partnerInCutscene) {
        if (isHost) return;
        lastAnyPedBatchRecvMs_ = nowMs;
        uint8_t cnt = std::min<uint8_t>(batch.count, MAX_PEDS_PER_BATCH);
        for (uint8_t i = 0; i < cnt; ++i) {
            SyncedPedData pd{};
            if (!SanitizePedEntry(batch.peds[i], pd)) continue;
            if (pd.netId == 0) continue;
            if (partnerInCutscene && partnerPeds_.find(pd.netId) == partnerPeds_.end()) continue;
            auto& entry = partnerPeds_[pd.netId];
            entry.netId      = pd.netId;
            entry.data       = pd;
            entry.lastRecvMs = nowMs;
            PushPedPose(entry, pd, nowMs);
        }
    }

    // --- Host: scan local peds and broadcast the highest-priority batch ---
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
        if (hooks_.collectRemotePeds) hooks_.collectRemotePeds(skipPeds);

        float hx = 0, hy = 0, hz = 0;
        iv::GetCharCoordinates(localPed, &hx, &hy, &hz);

        // Priority anchors: Host + every connected remote player
        std::vector<policy::EntityPriorityRanker::PlayerAnchor> anchors;
        if (hooks_.collectAnchors) hooks_.collectAnchors(anchors);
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
                uint32_t mappedNet = hooks_.netIdForHostVehHandle
                                         ? hooks_.netIdForHostVehHandle(v) : 0u;
                if (mappedNet != 0) {
                    vehNet = mappedNet;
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

    // --- Partner: spawn / interpolate / damage-relay synced mission peds ---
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
                        ++Dc().modelTimeouts;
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
                    ++Dc().spawnFailures;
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
                iv::Vehicle v = hooks_.vehicleByNetId ? hooks_.vehicleByNetId(e.data.vehNetId) : 0;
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

    // Delete every spawned synced ped and clear all ped state (session reset).
    void ResetAll() {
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
        hostPedHandleToNet_.clear();
        hostPedNetToHandle_.clear();
    }

    // --- Accessors used by WorldSync / telemetry ---
    size_t Count(bool isHost) const {
        return isHost ? hostPedNetToHandle_.size() : partnerPeds_.size();
    }

    const std::unordered_map<uint32_t, SyncedPedEntry>& PartnerPeds() const { return partnerPeds_; }
    const std::unordered_map<iv::Ped, uint32_t>& HostPedHandleToNet() const { return hostPedHandleToNet_; }
    const std::unordered_map<uint32_t, iv::Ped>& HostPedNetToHandle() const { return hostPedNetToHandle_; }

private:
    uint32_t AllocateHostPedNetId(iv::Ped ped) {
        auto it = hostPedHandleToNet_.find(ped);
        if (it != hostPedHandleToNet_.end()) return it->second;
        uint32_t id = hooks_.allocNetId ? hooks_.allocNetId() : 0u;
        hostPedHandleToNet_[ped] = id;
        hostPedNetToHandle_[id]  = ped;
        return id;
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

    // Sanitize an incoming wire ped entry; false means "drop this entry".
    static bool SanitizePedEntry(const SyncedPedData& in, SyncedPedData& out) {
        out = in;
        if (!policy::WireSanitizer::IsValidWorldPos(out.posX, out.posY, out.posZ)) return false;
        if (!policy::WireSanitizer::IsValidVelocity(out.velX, out.velY, out.velZ)) {
            out.velX = 0.0f; out.velY = 0.0f; out.velZ = 0.0f;
        }
        out.heading = policy::WireSanitizer::SanitizeFinite(out.heading, 0.0f, -360.0f, 360.0f);
        out.aimX    = policy::WireSanitizer::SanitizeFinite(out.aimX, 0.0f, -12000.0f, 12000.0f);
        out.aimY    = policy::WireSanitizer::SanitizeFinite(out.aimY, 0.0f, -12000.0f, 12000.0f);
        out.aimZ    = policy::WireSanitizer::SanitizeFinite(out.aimZ, -500.0f, -500.0f, 4000.0f);
        return true;
    }

    telem::DeepCounters& Dc() {
        return hooks_.deepCounters ? *hooks_.deepCounters : fallbackCounters_;
    }

    Hooks hooks_;
    telem::DeepCounters fallbackCounters_{};

    std::unordered_map<uint32_t, SyncedPedEntry> partnerPeds_;
    std::unordered_map<iv::Ped, uint32_t>        hostPedHandleToNet_;
    std::unordered_map<uint32_t, iv::Ped>        hostPedNetToHandle_;
    std::vector<iv::Ped>                         tmpPeds_;
    uint32_t                                     lastAnyPedBatchRecvMs_ = 0;
};

} // namespace gciv