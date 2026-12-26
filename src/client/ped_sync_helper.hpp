#pragma once

// Synced mission/combat ped subsystem, extracted from world_sync.hpp so both
// stay reviewable: Host-side ped scanning/batching plus Partner-side synced
// ped spawning, interpolation, damage relay and cleanup.
// No dependency on world_sync.hpp (no circular include): every cross-subsystem
// action is injected via small callbacks in Hooks.

#include "../shared/mission_ped_outfit.hpp"
#include "../shared/mission_combat_objectives.hpp"
#include "../shared/gone_peds_policy.hpp"
#include "../shared/ped_combat_policy.hpp"
#include "../shared/ped_regroup_policy.hpp"
#include "../shared/ped_sit_policy.hpp"
#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"
#include "../shared/vehicle_seat_policy.hpp"
#include "deep_telemetry.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "player_damage_filter.hpp"
#include "script_attack_orders.hpp"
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
    uint32_t      goneMs = 0;   // the Host said he no longer exists; a newer snapshot means a new ped with this id
    policy::LatestSequence stateSequence;
    iv::Ped       handle = 0;
    uint32_t      streamingModel = 0;
    bool          waitingForLoad = false;
    uint32_t      assignedRoom = 0;
    uint32_t      streamStartMs = 0;
    uint32_t      nextSpawnTryMs = 0;
    uint32_t      seatChangeMs = 0;   // last try to move him to another seat of his car
    uint32_t      lastWeapon = 0;
    uint32_t      lastKnownHealth = 200;
    uint32_t      lastCombatMs = 0; // last PedBatch that reported this ped fighting
    uint32_t      lastUnattributedLogMs = 0;
    bool          collisionProof = false;
    uint32_t      ragdollProofUntilMs = 0;
    uint32_t      lastTaskMs = 0;
    uint32_t      lastMoveTaskMs = 0;
    policy::IndoorWalkRetry walkRetry;
    uint32_t      lastWalkMode = 0;
    float         lastWalkGoalX = 0.0f;
    float         lastWalkGoalY = 0.0f;
    float         lastWalkGoalZ = 0.0f;
    uint32_t      hitReactUntilMs = 0;
    uint32_t      lethalHitMs = 0;
    uint32_t      lastLocalHitMs = 0;
    bool          shootingAtPartner = false;
    bool          lastKnownDead = false;
    uint32_t      spawnMs = 0;
    bool          physicsWoken = false;
    uint32_t      lastVertSnapMs = 0;
    uint32_t      lastKillTryMs = 0;
    uint8_t       killRetries = 0;
    uint32_t      lastAmmoTopUpMs = 0;
    policy::AimShootAnimPolicy::Mode lastAimMode = policy::AimShootAnimPolicy::Mode::Idle;
    float         lastAimX = 0.0f;
    float         lastAimY = 0.0f;
    float         lastAimZ = 0.0f;
    ext::PedPoseRing poses;
    policy::MissionPedOutfit outfit;
    policy::PedKnockdown knockdown;
    policy::PedSitPolicy::State sit;
};

class PedSyncHelper {
public:
    struct Hooks {
        std::function<uint32_t()> allocNetId;
        std::function<void(std::vector<policy::EntityPriorityRanker::PlayerAnchor>&)> collectAnchors;
        std::function<void(std::unordered_set<iv::Ped>&)> collectRemotePeds;
        std::function<uint32_t(iv::Vehicle)> netIdForHostVehHandle;
        std::function<iv::Vehicle(uint32_t)> vehicleByNetId;
        std::function<iv::Ped()> getHostPed;
        std::function<void(std::unordered_map<iv::Ped, policy::PedCombatPolicy::Mark>&)> collectMarkedPeds;
        telem::DeepCounters* deepCounters = nullptr;
    };

    void Configure(Hooks hooks) { hooks_ = std::move(hooks); }

    // --- Incoming PedBatch (Partner side) ---
    void OnPedBatch(const PedBatchPayload& batch, uint32_t source, uint32_t sequence,
                    uint32_t nowMs, bool partnerInCutscene) {
        if (outfitSource_ != source) {
            for (auto& pair : partnerPeds_) {
                pair.second.outfit = {};
                pair.second.stateSequence = {};
            }
            outfitSource_ = source;
        }
        lastAnyPedBatchRecvMs_ = nowMs;
        uint8_t cnt = std::min<uint8_t>(batch.count, MAX_PEDS_PER_BATCH);
        for (uint8_t i = 0; i < cnt; ++i) {
            SyncedPedData pd{};
            if (!SanitizePedEntry(batch.peds[i], pd)) continue;
            if (pd.netId == 0) continue;
            if (partnerInCutscene && partnerPeds_.find(pd.netId) == partnerPeds_.end()) continue;
            auto& entry = partnerPeds_[pd.netId];
            if (!entry.stateSequence.Accept(sequence)) continue;
            entry.netId      = pd.netId;
            entry.data       = pd;
            entry.goneMs     = 0;
            entry.lastRecvMs = nowMs;
            if ((pd.flags & (NPF_IN_COMBAT | NPF_SHOOTING)) != 0) entry.lastCombatMs = nowMs ? nowMs : 1u;
            if ((pd.flags & NPF_MISSION_PED) != 0) entry.outfit.Observe(pd.modelHash, sequence, pd.reserved);
            PushPedPose(entry, pd, nowMs);
        }
    }

    // Partner. True: text was ours. A body stays its usual time: he may be looking at it.
    bool OnGone(const char* text, uint32_t nowMs) {
        if (std::strncmp(text, "PGN:", 4) != 0) return false;
        for (uint32_t id : policy::GonePeds::Decode(text)) {
            const auto it = partnerPeds_.find(id);
            if (it != partnerPeds_.end() && !(it->second.data.flags & NPF_DEAD)) it->second.goneMs = nowMs ? nowMs : 1u;
        }
        return true;
    }

    // Latch single-frame Host NPC gunshots every tick so 15 Hz PedBatch never misses semi-auto fire
    void PollHostTrackedPedShots(uint32_t nowMs) {
        const uint32_t stamp = (nowMs != 0u) ? nowMs : 1u;
        for (const auto& kv : hostPedHandleToNet_) {
            iv::Ped p = kv.first;
            if (iv::DoesCharExist(p) && iv::IsCharShooting(p)) {
                hostPedLastShotMs_[p] = stamp;
            }
        }
    }

    // --- Host: scan local peds and broadcast the highest-priority batch ---
    void SendHostPedBatch(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
        for (auto it = hostPedHandleToNet_.begin(); it != hostPedHandleToNet_.end();) {
            if (!iv::DoesCharExist(it->first)) {
                if (gonePeds_.size() < 64u) gonePeds_.push_back(it->second);
                hostPedNetToHandle_.erase(it->second);
                hostPedLastShotMs_.erase(it->first);
                hostHurtByMs_.erase(it->first);
                it = hostPedHandleToNet_.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = hostVehSeatPedNet_.begin(); it != hostVehSeatPedNet_.end();) {
            bool stillAlive = (hostPedNetToHandle_.find(it->second.netId) != hostPedNetToHandle_.end());
            if (!stillAlive && policy::TimeDiffMs(nowMs, it->second.lastUsedMs) >
                                   static_cast<int32_t>(policy::VehiclePedSeatPolicy::kHostSeatReuseStaleMs)) {
                it = hostVehSeatPedNet_.erase(it);
            } else {
                ++it;
            }
        }

        if (!gonePeds_.empty()) {
            CoopCmdPayload cmd{};
            cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
            std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:%s", policy::GonePeds::Encode(gonePeds_).c_str());
            net.SendReliable(MsgType::CoopCmd, cmd);
            gonePeds_.erase(gonePeds_.begin(), gonePeds_.begin() + std::min(gonePeds_.size(), policy::GonePeds::kPerMessage));
        }

        ObserveHostility(nowMs, localPed);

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
            bool    isMission;
            uint32_t vehNet;
            int8_t  seat;
        };
        std::vector<Cand> cands;
        cands.reserve(tmpPeds_.size());

        for (iv::Ped p : tmpPeds_) {
            if (skipPeds.count(p)) continue;
            float px = 0, py = 0, pz = 0;
            iv::GetCharCoordinates(p, &px, &py, &pz);
            const float dHost = Math::Dist3D(hx, hy, hz, px, py, pz);
            const bool isMission = !IVHooks::Instance().IsPedAmbient(p);
            const float minDist = policy::EntityPriorityRanker::MinDistToPlayers(
                px, py, pz, anchors.data(), anchors.size());
            if (!policy::MissionCombatObjectives::ShouldStreamPed(dHost, minDist, isMission)) continue;

            bool combat      = iv::IsPedInCombat(p);
            bool shootingNow = iv::IsCharShooting(p);
            if (shootingNow) hostPedLastShotMs_[p] = (nowMs != 0u) ? nowMs : 1u;
            auto shotIt = hostPedLastShotMs_.find(p);
            bool shooting = shootingNow ||
                (shotIt != hostPedLastShotMs_.end() &&
                 policy::AimShootAnimPolicy::IsShotLatched(shotIt->second, nowMs, 380u));
            bool dead        = iv::IsCharDead(p);
            uint32_t wep   = 0;
            iv::GetCurrentCharWeapon(p, &wep);

            uint32_t vehNet = 0;
            int8_t seat = -2;
            if (iv::IsCharInAnyCar(p)) {
                iv::Vehicle v = 0;
                iv::StoreCarCharIsInNoSave(p, &v);
                uint32_t mappedNet = hooks_.netIdForHostVehHandle
                                         ? hooks_.netIdForHostVehHandle(v) : 0u;
                if (mappedNet != 0) {
                    iv::Ped drv = 0;
                    iv::GetDriverOfCar(v, &drv);
                    if (drv == p) {
                        vehNet = mappedNet;
                        seat   = -1;
                    } else {
                        uint32_t maxP = 0;
                        iv::GetMaximumNumberOfPassengers(v, &maxP);
                        for (uint32_t s = 0; s < std::min<uint32_t>(maxP, 8); ++s) {
                            iv::Ped occ = 0;
                            iv::GetCharInCarPassengerSeat(v, s, &occ);
                            if (occ == p) {
                                vehNet = mappedNet;
                                seat   = static_cast<int8_t>(s);
                                break;
                            }
                        }
                    }
                }
            }

            if (policy::EntityPriorityRanker::SkipBody(dead, isMission, hostPedHandleToNet_.count(p) != 0, minDist)) continue;

            float score = policy::EntityPriorityRanker::ScorePed(
                minDist, combat, shooting, wep != 0, vehNet != 0, isMission) +
                (dead && !isMission ? policy::EntityPriorityRanker::kBodyPenalty : 0.0f);
            cands.push_back({ p, score, combat, shooting, isMission, vehNet, seat });
        }

        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score < b.score; });

        auto SendPedBatch = [&](size_t begin, size_t maxCount, uint8_t fullSnapshot) {
            PedBatchPayload batch{};
            batch.timestampMs    = nowMs;
            batch.isFullSnapshot = fullSnapshot;

            uint8_t outCount = 0;
            const size_t limit = std::min<size_t>(maxCount, MAX_PEDS_PER_BATCH);
            for (size_t i = begin; i < cands.size() && outCount < limit; ++i) {
                const auto& c = cands[i];
                SyncedPedData& dst = batch.peds[outCount++];
                std::memset(&dst, 0, sizeof(dst));
                dst.netId = AllocateHostPedNetId(c.ped, c.vehNet, c.seat, c.isMission, nowMs);
                iv::GetCharModel(c.ped, &dst.modelHash);
                iv::GetCurrentCharWeapon(c.ped, &dst.weaponHash);
                uint32_t hp = 200;
                iv::GetCharHealth(c.ped, &hp);
                dst.health = static_cast<int16_t>(std::min<uint32_t>(hp, 30000));
                iv::GetCharCoordinates(c.ped, &dst.posX, &dst.posY, &dst.posZ);
                iv::GetCharVelocity(c.ped, &dst.velX, &dst.velY, &dst.velZ);
                iv::GetCharHeading(c.ped, &dst.heading);
                bool aimedAtAnchor = false;
                // A companion shoots the way he faces: a player in front of him is not his target.
                const bool enemy = (c.inCombat || c.shooting) && c.isMission && IsHostEnemy(c.ped, nowMs);
                if ((c.inCombat || c.shooting) && (enemy || !c.isMission)) {
                    const float hRad = dst.heading * policy::AimShootAnimPolicy::kDegToRad;
                    const float fx = -std::sin(hRad), fy = std::cos(hRad);
                    float bestD = 45.0f;
                    for (const auto& anc : anchors) {
                        float adx = anc.x - dst.posX, ady = anc.y - dst.posY;
                        float hLen = std::hypot(adx, ady);
                        if (hLen < 1.0f || hLen > bestD) continue;
                        float dot = (adx * fx + ady * fy) / hLen;
                        if (dot >= 0.5f) {
                            bestD = hLen;
                            dst.aimX = anc.x;
                            dst.aimY = anc.y;
                            dst.aimZ = anc.z + 0.35f;
                            aimedAtAnchor = true;
                        }
                    }
                }
                if (!aimedAtAnchor) {
                    iv::GetOffsetFromCharInWorldCoords(c.ped, 0.0f, 20.0f, 0.4f, &dst.aimX, &dst.aimY, &dst.aimZ);
                }
                dst.vehNetId  = c.vehNet;
                dst.seatIndex = c.seat;

                uint16_t f = NPF_NONE;
                if (iv::IsCharDead(c.ped)) f |= NPF_DEAD;
                if (c.isMission)           f |= NPF_MISSION_PED;
                if (c.inCombat)            f |= NPF_IN_COMBAT | NPF_HOSTILE;
                if (c.shooting)            f |= NPF_SHOOTING;
                if (enemy)                 f |= NPF_ENEMY;
                if (c.vehNet != 0)         f |= NPF_IN_VEHICLE;
                if (!(f & (NPF_DEAD | NPF_IN_VEHICLE)) && iv::IsPedRagdoll(c.ped)) f |= NPF_RAGDOLL;
                if (!(f & (NPF_DEAD | NPF_IN_VEHICLE)) && iv::IsCharSittingIdle(c.ped)) f |= NPF_SITTING;
                dst.flags = f;
                if (c.isMission) SampleOutfit(c.ped, outfitComponent_, dst.reserved);
            }
            batch.count = outCount;
            net.SendUnreliable(MsgType::PedBatch, batch);
        };

        // Send top 20 high-priority peds (mission/combat first) + up to 8 overflow peds
        SendPedBatch(0, MAX_PEDS_PER_BATCH, 1);
        if (cands.size() > MAX_PEDS_PER_BATCH) {
            SendPedBatch(MAX_PEDS_PER_BATCH, 8u, 0);
        }
        outfitComponent_ = (outfitComponent_ + 1u) % policy::MissionPedOutfit::kComponentCount;
    }

    // Host: once per batch, who is marked by the mission and who has shot at a player. The damage filter
    // sees hits on a teammate's copy, which it rejects, so the copy itself never shows them.
    void ObserveHostility(uint32_t nowMs, iv::Ped me) {
        const uint32_t stamp = nowMs ? nowMs : 1u;
        PlayerDamageFilter::Instance().DrainAttackers([&](const void* attacker) {
            for (const auto& kv : hostPedHandleToNet_) {
                if (IVHooks::Instance().PedAddress(kv.first) == attacker) hostHurtByMs_[kv.first] = stamp;
            }
        });
        for (const auto& kv : hostPedHandleToNet_) {
            if (iv::DoesCharExist(kv.first) && iv::HasCharBeenDamagedByChar(me, kv.first)) hostHurtByMs_[kv.first] = stamp;
        }
        if (hooks_.collectMarkedPeds && nowMs - markedPedsMs_ >= 500u) {
            markedPedsMs_ = nowMs;
            hooks_.collectMarkedPeds(markedPeds_);
            ScriptAttackOrders::Instance().Prune();
        }
    }

    // Host: see PedCombatPolicy::IsEnemy. Having shot at a player counts for a while.
    bool IsHostEnemy(iv::Ped p, uint32_t nowMs) const {
        uint32_t group = 0;
        iv::GetPlayerGroup(iv::GetPlayerId(), &group);
        const auto hurt = hostHurtByMs_.find(p);
        const auto mark = markedPeds_.find(p);
        return policy::PedCombatPolicy::IsEnemy(
            iv::IsGroupMember(p, group), mark != markedPeds_.end() ? mark->second : policy::PedCombatPolicy::Mark::None,
            hurt != hostHurtByMs_.end() && policy::PedCombatPolicy::IsRecent(hurt->second, nowMs, 30000u),
            ScriptAttackOrders::Instance().Has(p));
    }

    // Partner: does this enemy, who is shooting on the Host's screen, shoot at the Partner here?
    bool TargetsPartner(const SyncedPedEntry& e, iv::Ped localPed, uint32_t nowMs, float x, float y, float z,
                        float toPartner) const {
        using P = policy::PedCombatPolicy;
        const bool alive = !iv::IsCharDead(localPed);
        if (P::ShouldRetaliate(e.data.flags, e.lastLocalHitMs, nowMs, alive, toPartner)) return true;
        const iv::Ped host = hooks_.getHostPed ? hooks_.getHostPed() : 0;
        if (!host || !iv::DoesCharExist(host)) return false;
        float hx = 0, hy = 0, hz = 0;
        iv::GetCharCoordinates(host, &hx, &hy, &hz);
        const float toHost = Math::Dist3D(x, y, z, hx, hy, hz);
        const bool picks = P::PicksPartner(e.data.flags, e.shootingAtPartner, alive, toPartner, toHost);
#ifdef GCIV_PLAYTEST
        static uint32_t traceMs = 0;
        if (nowMs - traceMs >= 500u) {
            traceMs = nowMs;
            GCIV_LOG("Combat: ped %u shooting, flags %02X, partner %.0f m host %.0f m sees partner %d -> %s", e.netId, e.data.flags,
                     toPartner, toHost, iv::HasCharSpottedChar(e.handle, localPed) ? 1 : 0, picks ? "partner" : "host");
        }
#endif
        return picks && (e.shootingAtPartner || iv::HasCharSpottedChar(e.handle, localPed));
    }

    static void SafeDeletePed(iv::Ped& p) {
        if (p == 0) return;
        if (iv::DoesCharExist(p)) {
            if (iv::IsCharInAnyCar(p)) {
                float px = 0, py = 0, pz = 0;
                iv::GetCharCoordinates(p, &px, &py, &pz);
                iv::WarpCharFromCarToCoord(p, px, py,
                    policy::PedVerticalSyncPolicy::CenterZToFeetZ(pz + 0.5f));
            }
            iv::Ped copy = p;
            iv::DeleteChar(&copy);
            if (iv::DoesCharExist(p)) {
                iv::Ped copy2 = p;
                iv::MarkCharAsNoLongerNeeded(&copy2);
            }
        } else {
            // Reclaim stale CScriptEntities (0x012BD0C4) slot even if ped already vanished
            iv::Ped stale = p;
            iv::DeleteChar(&stale);
        }
        p = 0;
    }

    void EjectPedsFromVehicle(iv::Vehicle veh) {
        if (veh == 0) return;
        for (auto& pkv : partnerPeds_) {
            if (iv::DoesCharExist(pkv.second.handle) && iv::IsCharInCar(pkv.second.handle, veh)) {
                // SafeDeletePed warps out first (crash-safe) and deletes the ped so expiring
                // synced vehicles NEVER dump orphan NPCs into the middle of the road.
                SafeDeletePed(pkv.second.handle);
            }
        }
    }

    bool EvictLowestPriorityPartnerPed(float lx, float ly, float lz) {
        iv::Ped localPed = iv::GetLocalPlayerPed();
        iv::Vehicle localVeh = 0;
        if (iv::DoesCharExist(localPed) && iv::IsCharInAnyCar(localPed)) {
            iv::StoreCarCharIsInNoSave(localPed, &localVeh);
        }

        uint32_t bestNetId = 0;
        float bestScore = -1e9f; // higher = better eviction candidate
        for (const auto& kv : partnerPeds_) {
            const SyncedPedEntry& e = kv.second;
            if (!iv::DoesCharExist(e.handle)) continue;
            if (localVeh != 0 && iv::IsCharInCar(e.handle, localVeh)) continue;
            bool isDead = ((e.data.flags & NPF_DEAD) != 0) || iv::IsCharDead(e.handle);
            bool isHigh = (e.data.flags & (NPF_MISSION_PED | NPF_IN_COMBAT | NPF_SHOOTING | NPF_HOSTILE)) != 0;
            if (!isDead && isHigh) continue;
            float dist = Math::Dist3D(lx, ly, lz, e.data.posX, e.data.posY, e.data.posZ);
            float score = dist + (isDead ? 10000.0f : 0.0f);
            if (score > bestScore) {
                bestScore = score;
                bestNetId = kv.first;
            }
        }
        if (bestNetId == 0) return false;
        auto it = partnerPeds_.find(bestNetId);
        if (it == partnerPeds_.end()) return false;
        SafeDeletePed(it->second.handle);
        if ((it->second.data.flags & NPF_DEAD) != 0) {
            if (it->second.streamingModel != 0) {
                iv::MarkModelAsNoLongerNeeded(it->second.streamingModel);
                it->second.streamingModel = 0;
            }
            partnerPeds_.erase(it);
        }
        return true;
    }

    // --- Partner: spawn / interpolate / damage-relay synced mission peds ---
    void UpdatePartnerSyncedPeds(uint32_t nowMs, float dt, iv::Ped localPed, NetClient& net,
                                 bool pauseAmbientStreams = false) {
        float lx = 0, ly = 0, lz = 0;
        iv::GetCharCoordinates(localPed, &lx, &ly, &lz);

        iv::GetAllPedHandles(tmpPeds_);
        size_t totalPedPool = tmpPeds_.size();
        // Pre-loop pressure relief so Partner's ped pool stays comfortably < 58
        for (int trim = 0; trim < 2 && totalPedPool >= 58u; ++trim) {
            if (EvictLowestPriorityPartnerPed(lx, ly, lz)) {
                if (totalPedPool > 0) --totalPedPool;
            } else {
                break;
            }
        }

        size_t activeSpawnedPeds = 0;
        size_t activePedStreams  = 0;
        for (const auto& kv : partnerPeds_) {
            if (iv::DoesCharExist(kv.second.handle)) ++activeSpawnedPeds;
            if (kv.second.streamingModel != 0) ++activePedStreams;
        }
        static constexpr size_t kMaxPartnerAmbientSpawned = 14;
        static constexpr size_t kMaxPartnerTotalSpawned   = 26;
        static constexpr size_t kMaxAmbientPoolTotal      = 46;
        static constexpr size_t kMaxMissionPoolTotal      = 60;
        static constexpr size_t kMaxConcurrentPedStreams  = 3;

        // Only expire stale peds while Host is actively streaming batches (pause-menu safe)
        const bool hostStreamingPeds = (lastAnyPedBatchRecvMs_ != 0 && (nowMs - lastAnyPedBatchRecvMs_) < 1500);

        struct SpawnCand {
            uint32_t netId;
            bool     isHighPrio;
            float    dist;
        };
        std::vector<SpawnCand> spawnCands;
        spawnCands.reserve(partnerPeds_.size());

        // Snapshot remote player ped handles once so we never overwrite or delete a human seat occupant
        std::unordered_set<iv::Ped> remotePedSet;
        if (hooks_.collectRemotePeds) hooks_.collectRemotePeds(remotePedSet);

        // Pass 0: enforce at most 1 alive NPF_IN_VEHICLE claimant per (vehNetId, seatIndex)
        {
            std::unordered_map<uint64_t, uint32_t> seatWinner;
            std::vector<uint32_t> loserNets;
            for (const auto& kv : partnerPeds_) {
                const SyncedPedEntry& e = kv.second;
                if ((e.data.flags & NPF_IN_VEHICLE) == 0 || (e.data.flags & NPF_DEAD) != 0) continue;
                uint64_t key = policy::VehiclePedSeatPolicy::MakeSeatKey(e.data.vehNetId, e.data.seatIndex);
                if (key == 0ull) continue;
                bool candHigh = (e.data.flags & (NPF_IN_COMBAT | NPF_SHOOTING | NPF_MISSION_PED | NPF_HOSTILE)) != 0;
                auto wit = seatWinner.find(key);
                if (wit == seatWinner.end()) {
                    seatWinner[key] = e.netId;
                } else {
                    const SyncedPedEntry& w = partnerPeds_.at(wit->second);
                    bool winHigh = (w.data.flags & (NPF_IN_COMBAT | NPF_SHOOTING | NPF_MISSION_PED | NPF_HOSTILE)) != 0;
                    if (policy::VehiclePedSeatPolicy::ShouldCandidateReplaceSeatWinner(
                            e.lastRecvMs, candHigh, e.netId, w.lastRecvMs, winHigh, w.netId)) {
                        loserNets.push_back(wit->second);
                        wit->second = e.netId;
                    } else {
                        loserNets.push_back(e.netId);
                    }
                }
            }
            for (uint32_t deadNet : loserNets) {
                auto lit = partnerPeds_.find(deadNet);
                if (lit == partnerPeds_.end()) continue;
                if (lit->second.streamingModel != 0) {
                    iv::MarkModelAsNoLongerNeeded(lit->second.streamingModel);
                    lit->second.streamingModel = 0;
                    if (activePedStreams > 0) --activePedStreams;
                }
                if (lit->second.handle != 0) {
                    bool ex = iv::DoesCharExist(lit->second.handle);
                    SafeDeletePed(lit->second.handle);
                    if (ex) {
                        if (activeSpawnedPeds > 0) --activeSpawnedPeds;
                        if (totalPedPool > 0) --totalPedPool;
                    }
                }
                partnerPeds_.erase(lit);
            }
        }

        // Pass 1: expiry + collect unspawned candidates for priority-ordered spawning
        for (auto it = partnerPeds_.begin(); it != partnerPeds_.end();) {
            SyncedPedEntry& e = it->second;
            e.waitingForLoad = false;
            float distToLocal = Math::Dist3D(lx, ly, lz, e.data.posX, e.data.posY, e.data.posZ);
            bool existed = iv::DoesCharExist(e.handle);
            bool isDeadPed = ((e.data.flags & NPF_DEAD) != 0) || (existed && iv::IsCharDead(e.handle));
            bool isHighPrio = (e.data.flags & (NPF_IN_COMBAT | NPF_SHOOTING | NPF_MISSION_PED | NPF_HOSTILE)) != 0;
            bool isImportantPed = isHighPrio || (e.data.vehNetId != 0);
            float maxSpawnDist = isImportantPed ? 130.0f : 85.0f;

            const bool isSpawnedOrStreaming = existed || e.streamingModel != 0;
            const bool isInVehData = ((e.data.flags & NPF_IN_VEHICLE) != 0 && e.data.vehNetId != 0);
            uint32_t expiryMs = policy::VehiclePedSeatPolicy::PartnerPedExpiryMs(
                isSpawnedOrStreaming, isDeadPed, isHighPrio, isInVehData, distToLocal, totalPedPool);

            bool staleExpired = policy::GonePeds::Remove(e.goneMs, nowMs) || (hostStreamingPeds && (nowMs - e.lastRecvMs > expiryMs));
            if (staleExpired || (distToLocal > maxSpawnDist + 30.0f)) {
                if (e.streamingModel != 0) {
                    iv::MarkModelAsNoLongerNeeded(e.streamingModel);
                    e.streamingModel = 0;
                    if (activePedStreams > 0) --activePedStreams;
                }
                if (e.handle != 0) {
                    SafeDeletePed(e.handle);
                    if (existed) {
                        if (activeSpawnedPeds > 0) --activeSpawnedPeds;
                        if (totalPedPool > 0) --totalPedPool;
                    }
                }
                it = partnerPeds_.erase(it);
                continue;
            }

            if (!existed) {
                // Reclaim stale CScriptEntities (0x012BD0C4) slot before respawning
                if (e.handle != 0) {
                    SafeDeletePed(e.handle);
                }
                if (distToLocal <= maxSpawnDist) {
                    spawnCands.push_back({ e.netId, isHighPrio, distToLocal });
                }
            }
            ++it;
        }

        // Pass 2: priority-ordered spawning (mission/combat enemies FIRST, nearest first)
        std::sort(spawnCands.begin(), spawnCands.end(), [](const SpawnCand& a, const SpawnCand& b) {
            if (a.isHighPrio != b.isHighPrio) return a.isHighPrio;
            return a.dist < b.dist;
        });

        for (const auto& sc : spawnCands) {
            auto it = partnerPeds_.find(sc.netId);
            if (it == partnerPeds_.end()) continue;
            SyncedPedEntry& e = it->second;
            if (iv::DoesCharExist(e.handle)) continue;

            // Never spawn an in-vehicle NPC floating on foot before its synced car exists,
            // and never spawn onto the road if the target seat is occupied by a human player!
            const bool wantInVeh = ((e.data.flags & NPF_IN_VEHICLE) != 0 && e.data.vehNetId != 0);
            iv::Vehicle targetVeh = (wantInVeh && hooks_.vehicleByNetId) ? hooks_.vehicleByNetId(e.data.vehNetId) : 0;
            const bool vehReady  = wantInVeh && iv::DoesVehicleExist(targetVeh);
            if (policy::PedVerticalSyncPolicy::ShouldDeferVehiclePedSpawn(wantInVeh, e.data.vehNetId, vehReady)) {
                continue;
            }
            iv::Ped preSeatOcc = 0;
            if (wantInVeh && vehReady) {
                bool blockedHuman = false;
                if (e.data.seatIndex < 0) {
                    iv::GetDriverOfCar(targetVeh, &preSeatOcc);
                    iv::Vehicle localUsing = 0;
                    iv::GetCarCharIsUsing(localPed, &localUsing);
                    if (preSeatOcc == localPed || localUsing == targetVeh ||
                        (preSeatOcc != 0 && remotePedSet.count(preSeatOcc) > 0)) {
                        blockedHuman = true;
                    }
                } else if (e.data.seatIndex >= 0) {
                    iv::GetCharInCarPassengerSeat(targetVeh, static_cast<uint32_t>(e.data.seatIndex), &preSeatOcc);
                    if (preSeatOcc == localPed ||
                        (preSeatOcc != 0 && remotePedSet.count(preSeatOcc) > 0)) {
                        blockedHuman = true;
                    }
                }
                if (blockedHuman) continue;
            }

            if (e.nextSpawnTryMs != 0 && static_cast<int32_t>(nowMs - e.nextSpawnTryMs) < 0) {
                continue;
            }

            // Pool & concurrency gating: mission/combat peds steal slots from ambient peds
            if (sc.isHighPrio) {
                if (activeSpawnedPeds >= kMaxPartnerTotalSpawned || totalPedPool >= kMaxMissionPoolTotal) {
                    if (EvictLowestPriorityPartnerPed(lx, ly, lz)) {
                        if (activeSpawnedPeds > 0) --activeSpawnedPeds;
                        if (totalPedPool > 0) --totalPedPool;
                    } else if (activeSpawnedPeds >= kMaxPartnerTotalSpawned) {
                        continue;
                    }
                }
            } else {
                if (activeSpawnedPeds >= kMaxPartnerAmbientSpawned ||
                    totalPedPool >= kMaxAmbientPoolTotal ||
                    telem::GetAvailVirtualMB() < 950u) {
                    continue;
                }
            }

            uint32_t model = e.data.modelHash;
            if (model == 0 || model == iv::Models::PLAYER_NIKO || model == iv::Joaat("player") ||
                !iv::IsModelInCdimage(model) || !iv::IsThisModelAPed(model)) {
                model = iv::Models::MultiplayerMale();
            }
            if (e.streamingModel != model) {
                size_t streamLimit = sc.isHighPrio ? (kMaxConcurrentPedStreams + 2u) : kMaxConcurrentPedStreams;
                if ((!sc.isHighPrio && pauseAmbientStreams) || (e.streamingModel == 0 && activePedStreams >= streamLimit)) {
                    continue;
                }
                if (e.streamingModel != 0) {
                    iv::MarkModelAsNoLongerNeeded(e.streamingModel);
                } else {
                    ++activePedStreams;
                }
                e.streamingModel = model;
                e.streamStartMs  = nowMs;
                iv::RequestModel(model);
            }
            if (!iv::HasModelLoaded(model)) {
                if (nowMs - e.streamStartMs > 4000u) {
                    ++Dc().modelTimeouts;
                    iv::MarkModelAsNoLongerNeeded(model);
                    e.streamingModel = 0;
                    if (activePedStreams > 0) --activePedStreams;
                    e.nextSpawnTryMs = nowMs + 1500;
                } else {
                    e.waitingForLoad = true;
                }
                continue;
            }

            iv::Ped p = 0;
            const float feetZ = policy::PedVerticalSyncPolicy::CenterZToFeetZ(e.data.posZ);
            const bool pinPedCol = (sc.isHighPrio || sc.dist <= 60.0f);
            if (pinPedCol) {
                iv::RequestCollisionAtPosn(e.data.posX, e.data.posY, e.data.posZ);
            }
            iv::CreateChar(4, model, e.data.posX, e.data.posY, feetZ, &p, true);
            iv::MarkModelAsNoLongerNeeded(model);
            e.streamingModel = 0;
            if (activePedStreams > 0) --activePedStreams;
            if (!iv::DoesCharExist(p)) {
                ++Dc().spawnFailures;
                e.nextSpawnTryMs = nowMs + 1500;
                continue;
            }
            ++activeSpawnedPeds;
            ++totalPedPool;
            iv::SetCharDefaultComponentVariation(p);
            e.outfit.OnSpawn();
            iv::SetCharAsMissionChar(p);
            iv::SetBlockingOfNonTemporaryEvents(p, true);
            iv::SetCharDropsWeaponsWhenDead(p, false);
            // Clear bFixedWaitingForCollision (bit 0x8) & enroll nearby/high-prio NPCs in CLoadCollision
            // without pinning collision for ambient peds 100m+ away!
            if (pinPedCol) {
                iv::SetLoadCollisionForCharFlag(p, true);
            }
            iv::SetCharCollision(p, true);
            IVHooks::Instance().ClearPedWaitingForCollision(p);
            iv::FreezeCharPosition(p, false);
            iv::SetCharCoordinatesNoOffset(p, e.data.posX, e.data.posY, e.data.posZ);
            e.assignedRoom    = 0;
            e.handle          = p;
            e.spawnMs         = (nowMs != 0) ? nowMs : 1u;
            e.physicsWoken    = false;
            e.lastVertSnapMs  = 0;
            e.lastKillTryMs   = 0;
            e.killRetries     = 0;
            e.lastKnownHealth = (e.data.health > 0) ? static_cast<uint32_t>(e.data.health) : 200u;
            e.lastKnownDead = false;
            e.knockdown = {};
            e.sit = {};
            e.lastLocalHitMs = 0;
            e.lethalHitMs = 0;
            e.shootingAtPartner = false;
            e.hitReactUntilMs = 0;
            e.collisionProof = false;
            iv::SetCharHealth(p, e.lastKnownHealth);
            iv::SetCharShootRate(p, 100u);
            iv::SetCharAccuracy(p, 15u); // authentic muzzle flash/suppression without laser-shredding Partner
            e.lastAimMode     = policy::AimShootAnimPolicy::Mode::Idle;
            e.lastAmmoTopUpMs = 0;
            if (wantInVeh && vehReady) {
                if (iv::DoesCharExist(preSeatOcc) && preSeatOcc != p &&
                    preSeatOcc != localPed && remotePedSet.count(preSeatOcc) == 0) {
                    float sx = 0, sy = 0, sz = 0;
                    iv::GetCharCoordinates(preSeatOcc, &sx, &sy, &sz);
                    iv::WarpCharFromCarToCoord(preSeatOcc, sx, sy,
                        policy::PedVerticalSyncPolicy::CenterZToFeetZ(sz + 0.5f));
                    iv::Ped stray = preSeatOcc;
                    iv::DeleteChar(&stray);
                }
                if (e.data.seatIndex < 0) iv::WarpCharIntoCar(p, targetVeh);
                else iv::WarpCharIntoCarAsPassenger(p, targetVeh, static_cast<uint32_t>(e.data.seatIndex));
                if (!iv::IsCharInCar(p, targetVeh)) {
                    SafeDeletePed(p);
                    e.handle = 0;
                    if (activeSpawnedPeds > 0) --activeSpawnedPeds;
                    if (totalPedPool > 0) --totalPedPool;
                    e.nextSpawnTryMs = nowMs + policy::VehiclePedSeatPolicy::kWarpFailBackoffMs;
                    continue;
                }
            }
        }

        // Pass 3: update all spawned synced peds
        const bool checkRooms = nowMs - lastRoomCheckMs_ >= 500u;
        uint32_t localInterior = 0, localKey = 0;
        if (checkRooms) {
            lastRoomCheckMs_ = nowMs;
            iv::GetInteriorFromChar(localPed, &localInterior);
            if (localInterior) localKey = iv::GetCharRoomKey(localPed);
        }
        for (auto it = partnerPeds_.begin(); it != partnerPeds_.end();) {
            SyncedPedEntry& e = it->second;
            if (policy::PedRegroupPolicy::ReleaseStream(e.streamingModel, e.waitingForLoad)) {
                iv::MarkModelAsNoLongerNeeded(e.streamingModel);
                e.streamingModel = 0;
            }
            if (!iv::DoesCharExist(e.handle)) {
                ++it;
                continue;
            }

            if (checkRooms && (localKey || e.assignedRoom))
                CheckMissionRoom(e, lx, ly, lz, localInterior, localKey);
            ApplyOutfit(e);

            // One-shot post-spawn physics wake once collision settles
            if (policy::PedVerticalSyncPolicy::ShouldWakeSpawnPhysics(e.spawnMs, e.physicsWoken, nowMs)) {
                IVHooks::Instance().ClearPedWaitingForCollision(e.handle);
                iv::FreezeCharPosition(e.handle, false);
                e.physicsWoken = true;
            }

            const bool hostDead = (e.data.flags & NPF_DEAD) != 0;
            if (hostDead || (e.data.flags & NPF_IN_VEHICLE)) e.knockdown = {};
            if (!hostDead) {
                CapturePartnerHit(e, localPed, nowMs, net);
                if (e.lastKnownDead) {
                    if (!policy::CollisionAndDamageGuard::IsWithinLethalBlowGrace(e.lethalHitMs, nowMs)) {
                        // The replica can die from local crossfire or a hit the
                        // Host rejected. Recreate it from the surviving original.
                        SafeDeletePed(e.handle);
                    }
                    ++it;
                    continue;
                }
            }

            // Apply authoritative dead / health state from Host
            if ((e.data.flags & NPF_DEAD) != 0) {
                // Eject dead ped from Partner car if Host says ped is no longer in a vehicle
                if ((e.data.flags & NPF_IN_VEHICLE) == 0 && iv::IsCharInAnyCar(e.handle)) {
                    iv::WarpCharFromCarToCoord(e.handle, e.data.posX, e.data.posY,
                        policy::PedVerticalSyncPolicy::CenterZToFeetZ(e.data.posZ));
                }
                if (!iv::IsCharDead(e.handle) &&
                    (e.lastKillTryMs == 0 || (nowMs - e.lastKillTryMs) >= 250u)) {
                    e.lastKillTryMs = (nowMs != 0) ? nowMs : 1u;
                    IVHooks::Instance().ClearPedWaitingForCollision(e.handle);
                    iv::FreezeCharPosition(e.handle, false);
                    iv::SetCharInvincible(e.handle, false);
                    iv::SetCharProofs(e.handle, false, false, false, false, false);
                    if (e.killRetries >= 1u && !iv::IsCharInAnyCar(e.handle)) {
                        iv::ClearCharTasksImmediately(e.handle);
                    }
                    uint32_t curHp = 200u;
                    iv::GetCharHealth(e.handle, &curHp);
                    // DAMAGE_CHAR queues CEventScriptCommand(CTaskComplexDie, bAffectDeadPed=true),
                    // bypassing SET_CHAR_HEALTH(0)'s in-vehicle bullet check and SetBlockingOfNonTemporaryEvents.
                    iv::DamageChar(e.handle, std::max<uint32_t>(curHp + 200u, 1000u), false);
                    e.lastKnownHealth = 0;
                    if (e.killRetries < 255u) ++e.killRetries;
                }
                // Fix catastrophic floor/rooftop corpse divergence (e.g. +8.6m roof vs street)
                if (!iv::IsCharInAnyCar(e.handle) && !iv::IsPedRagdoll(e.handle) &&
                    policy::PedVerticalSyncPolicy::CanApplyVerticalSnap(e.lastVertSnapMs, nowMs)) {
                    float dcx = 0, dcy = 0, dcz = 0;
                    iv::GetCharCoordinates(e.handle, &dcx, &dcy, &dcz);
                    float dHoriz = std::hypot(dcx - e.data.posX, dcy - e.data.posY);
                    if (policy::PedVerticalSyncPolicy::ShouldSnapVerticalDrift(
                            dcz, e.data.posZ, dHoriz, true, false, false)) {
                        iv::SetCharCoordinatesNoOffset(e.handle, e.data.posX, e.data.posY, e.data.posZ);
                        e.lastVertSnapMs = (nowMs != 0) ? nowMs : 1u;
                    }
                }
                ++it;
                continue;
            }
            if (policy::PedCombatPolicy::ReconcileLivingHealth(
                    e.data.health, e.hitReactUntilMs, nowMs, e.lastKnownHealth)) {
                iv::SetCharHealth(e.handle, e.lastKnownHealth);
            }

            // Weapon & ammo hygiene (sanitize via policy, showNow=true, re-equip if holstered, top up ammo)
            const uint32_t desiredWep = policy::IsValidGiveableWeapon(e.data.weaponHash) ? e.data.weaponHash : 0u;
            uint32_t curNpcWep = 0;
            if (desiredWep != 0u) iv::GetCurrentCharWeapon(e.handle, &curNpcWep);
            if (desiredWep != e.lastWeapon || (desiredWep != 0u && curNpcWep != desiredWep)) {
                if (desiredWep != 0u) {
                    if (!iv::HasCharGotWeapon(e.handle, desiredWep)) {
                        iv::GiveWeaponToChar(e.handle, desiredWep, 9999u, true);
                    }
                    iv::SetCurrentCharWeapon(e.handle, desiredWep, true);
                } else {
                    iv::SetCurrentCharWeapon(e.handle, 0, true);
                }
                e.lastWeapon = desiredWep;
            }
            if (desiredWep != 0u && (e.data.flags & NPF_SHOOTING) != 0 &&
                (nowMs - e.lastAmmoTopUpMs) >= 5000u) {
                e.lastAmmoTopUpMs = nowMs;
                iv::SetCharAmmo(e.handle, desiredWep, 9999u);
            }

            // Vehicle seat or on-foot interpolation: verify in-car state so NPF_IN_VEHICLE peds
            // NEVER stand frozen in the middle of the street when a seat is taken or car despawns.
            const bool wantInVeh = ((e.data.flags & NPF_IN_VEHICLE) != 0 && e.data.vehNetId != 0);
            iv::Vehicle targetVeh = (wantInVeh && hooks_.vehicleByNetId) ? hooks_.vehicleByNetId(e.data.vehNetId) : 0;
            const bool localVehExists = wantInVeh && iv::DoesVehicleExist(targetVeh);
            const bool pedInTargetVeh = localVehExists && iv::IsCharInCar(e.handle, targetVeh);
            bool seatBlockedByHuman = false;
            iv::Ped seatOccupant = 0;
            if (localVehExists && !pedInTargetVeh) {
                if (e.data.seatIndex < 0) {
                    iv::GetDriverOfCar(targetVeh, &seatOccupant);
                    iv::Vehicle localUsing = 0;
                    iv::GetCarCharIsUsing(localPed, &localUsing);
                    if (seatOccupant == localPed || localUsing == targetVeh ||
                        (seatOccupant != 0 && remotePedSet.count(seatOccupant) > 0)) {
                        seatBlockedByHuman = true;
                    }
                } else if (e.data.seatIndex >= 0) {
                    iv::GetCharInCarPassengerSeat(targetVeh, static_cast<uint32_t>(e.data.seatIndex), &seatOccupant);
                    if (seatOccupant == localPed ||
                        (seatOccupant != 0 && remotePedSet.count(seatOccupant) > 0)) {
                        seatBlockedByHuman = true;
                    }
                }
            }

            if (pedInTargetVeh) FollowSeatChange(e, targetVeh, localPed, nowMs);

            const auto vehAction = policy::VehiclePedSeatPolicy::DecidePartnerVehiclePedAction(
                wantInVeh, localVehExists, pedInTargetVeh, seatBlockedByHuman);
            if (vehAction == policy::VehiclePedSeatPolicy::PartnerVehiclePedAction::DeleteAndDefer) {
                SafeDeletePed(e.handle);
                e.nextSpawnTryMs = nowMs + policy::VehiclePedSeatPolicy::kWarpFailBackoffMs;
                ++it;
                continue;
            }
            if (vehAction == policy::VehiclePedSeatPolicy::PartnerVehiclePedAction::AttemptWarp) {
                if (iv::DoesCharExist(seatOccupant) && seatOccupant != e.handle &&
                    seatOccupant != localPed && remotePedSet.count(seatOccupant) == 0) {
                    float sx = 0, sy = 0, sz = 0;
                    iv::GetCharCoordinates(seatOccupant, &sx, &sy, &sz);
                    iv::WarpCharFromCarToCoord(seatOccupant, sx, sy,
                        policy::PedVerticalSyncPolicy::CenterZToFeetZ(sz + 0.5f));
                    iv::Ped stray = seatOccupant;
                    iv::DeleteChar(&stray);
                }
                if (e.data.seatIndex < 0) iv::WarpCharIntoCar(e.handle, targetVeh);
                else iv::WarpCharIntoCarAsPassenger(e.handle, targetVeh, static_cast<uint32_t>(e.data.seatIndex));
                if (!iv::IsCharInCar(e.handle, targetVeh)) {
                    SafeDeletePed(e.handle);
                    e.nextSpawnTryMs = nowMs + policy::VehiclePedSeatPolicy::kWarpFailBackoffMs;
                }
                ++it;
                continue;
            }
            if (vehAction == policy::VehiclePedSeatPolicy::PartnerVehiclePedAction::KeepInVehicle) {
                SetSeatedCollisionProof(e, true, false);
                // In-vehicle NPC drive-by shooting (e.g. enemy chase cars)
                using ASP = policy::AimShootAnimPolicy;
                const bool npcShoot = (e.data.flags & NPF_SHOOTING) != 0;
                const auto wantMode = ASP::DesiredMode(true, false, npcShoot, desiredWep);
                float px = 0, py = 0, pz = 0;
                iv::GetCharCoordinates(e.handle, &px, &py, &pz);
                float ax = e.data.aimX, ay = e.data.aimY, az = e.data.aimZ;
                ASP::SanitizeAimPoint(px, py, pz, e.data.heading, ax, ay, az);
                int32_t st = 7;
                if (e.lastAimMode == ASP::Mode::DriveByShoot) iv::GetScriptTaskStatus(e.handle, 0x34u, &st);
                const bool done    = (st != 0 && st != 1);
                const bool shifted = ASP::AimDirectionShifted(px, py, pz, e.lastAimX, e.lastAimY, e.lastAimZ, ax, ay, az);
                const auto act     = ASP::Decide(e.lastAimMode, wantMode, done, e.lastTaskMs, nowMs, shifted);
                if (act == ASP::Action::IssueDriveByShoot) {
                    iv::TaskDriveBy(e.handle, 0, 0, ax, ay, az, 120.0f, 8u, true, ASP::kDriveByFireRateShot);
                    e.lastTaskMs  = (nowMs != 0u) ? nowMs : 1u;
                    e.lastAimMode = ASP::Mode::DriveByShoot;
                    e.lastAimX = ax; e.lastAimY = ay; e.lastAimZ = az;
                } else if (act == ASP::Action::ClearToIdle) {
                    iv::ClearCharTasks(e.handle);
                    e.lastAimMode = ASP::Mode::Idle;
                }
                ++it;
                continue;
            }

            {
                const bool ragdollNow = iv::IsPedRagdoll(e.handle);
                if (ragdollNow) e.ragdollProofUntilMs = nowMs + policy::PedCombatPolicy::kRagdollProofTailMs;
                SetSeatedCollisionProof(e, false,
                    policy::PedCombatPolicy::RagdollProofActive(ragdollNow, e.ragdollProofUntilMs, nowMs));
                if (iv::IsCharInAnyCar(e.handle)) {
                    iv::WarpCharFromCarToCoord(e.handle, e.data.posX, e.data.posY,
                        policy::PedVerticalSyncPolicy::CenterZToFeetZ(e.data.posZ));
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

                bool ragdolling = iv::IsPedRagdoll(e.handle);
                if (e.knockdown.Observe(e.data.flags, nowMs - e.lastRecvMs, ragdolling)) {
                    iv::SwitchPedToRagdoll(e.handle, 650u);
                    e.lastMoveTaskMs = 0;
                    ragdolling = true;
                }
                const bool inHitReact = (e.hitReactUntilMs != 0 &&
                                         static_cast<int32_t>(nowMs - e.hitReactUntilMs) < 0);
                const bool isUnarmedBrawl = ((e.data.flags & NPF_IN_COMBAT) != 0 && desiredWep == 0);

                using ASP = policy::AimShootAnimPolicy;
                float spd = std::hypot(e.data.velX, e.data.velY);
                float horizD = std::hypot(cx - target.posX, cy - target.posY);
                const bool hasGun       = ASP::IsRangedFirearm(desiredWep);
                const bool npcShooting  = hasGun && !ragdolling && !inHitReact && ((e.data.flags & NPF_SHOOTING) != 0);
                const bool retaliating = npcShooting && TargetsPartner(e, localPed, nowMs, cx, cy, cz,
                                                                       Math::Dist3D(cx, cy, cz, lx, ly, lz));
                const bool npcCombatAim = hasGun && !ragdolling && !inHitReact && ((e.data.flags & NPF_IN_COMBAT) != 0) &&
                                          (spd <= 0.65f && d < 2.4f);
                const auto wantAimMode  = ASP::DesiredMode(false, npcCombatAim, npcShooting, desiredWep);
                const bool gunActive    = (wantAimMode != ASP::Mode::Idle);

                using Sit = policy::PedSitPolicy;
                const auto sitAct = Sit::Step(e.sit, Sit::Wants(e.data.flags) && !ragdolling && !inHitReact,
                                              iv::IsCharSittingIdle(e.handle), horizD, nowMs);
                if (sitAct == Sit::Act::Sit) {
                    iv::TaskUseNearestScenarioToPosWarp(e.handle, target.posX, target.posY, target.posZ, Sit::kChairM);
                    e.lastMoveTaskMs = 0;
                } else if (sitAct == Sit::Act::StandUp) {
                    iv::ClearCharTasksImmediately(e.handle);
                    e.lastMoveTaskMs = 0;
                }

                if (sitAct == Sit::Act::Sit || sitAct == Sit::Act::Hold) {
                    e.lastAimMode = ASP::Mode::Idle; // the chair holds him
                } else if (policy::ShouldTeleportSnap(cx - target.posX, cy - target.posY,
                                               cz - target.posZ, e.poses.teleportSnapDist)) {
                    iv::SetCharCoordinatesNoOffset(e.handle, target.posX, target.posY, target.posZ);
                    iv::SetCharHeading(e.handle, target.heading);
                    e.lastMoveTaskMs = 0;
                    e.lastAimMode    = ASP::Mode::Idle;
                } else if (policy::PedVerticalSyncPolicy::ShouldSnapVerticalDrift(
                               cz, target.posZ, horizD, false, ragdolling, inHitReact) &&
                           policy::PedVerticalSyncPolicy::CanApplyVerticalSnap(e.lastVertSnapMs, nowMs)) {
                    iv::SetCharCoordinatesNoOffset(e.handle, target.posX, target.posY, target.posZ);
                    e.lastVertSnapMs = (nowMs != 0) ? nowMs : 1u;
                    e.lastMoveTaskMs = 0;
                } else if (ragdolling || inHitReact) {
                    e.lastAimMode = ASP::Mode::Idle;
                    if (d > 8.5f) {
                        iv::SetCharCoordinatesNoOffset(e.handle, target.posX, target.posY, target.posZ);
                    }
                } else if (isUnarmedBrawl && d < 6.0f) {
                    e.lastAimMode = ASP::Mode::Idle;
                    if (e.lastTaskMs == 0 || (nowMs - e.lastTaskMs) >= 1200u) {
                        e.lastTaskMs = nowMs;
                        e.lastMoveTaskMs = 0;
                        // An ally's fist fight is never with one of the players.
                        const bool ally = (e.data.flags & (NPF_MISSION_PED | NPF_ENEMY)) == NPF_MISSION_PED;
                        iv::Ped combatTarget = ally ? 0 : localPed;
                        float bestD = ally ? 1e9f : Math::Dist3D(cx, cy, cz, lx, ly, lz);
                        if (!ally && hooks_.getHostPed) {
                            iv::Ped hostRp = hooks_.getHostPed();
                            if (hostRp && iv::DoesCharExist(hostRp) && !iv::IsCharDead(hostRp)) {
                                float hx = 0, hy = 0, hz = 0;
                                iv::GetCharCoordinates(hostRp, &hx, &hy, &hz);
                                float hd = Math::Dist3D(cx, cy, cz, hx, hy, hz);
                                if (hd < bestD) { bestD = hd; combatTarget = hostRp; }
                            }
                        }
                        if (bestD < 14.0f && iv::DoesCharExist(combatTarget)) {
                            iv::TaskCombat(e.handle, combatTarget);
                        }
                    }
                } else if (gunActive) {
                    // Priority: keep CTaskComplexGun alive without walk/heading clobber!
                    float ax = e.data.aimX, ay = e.data.aimY, az = e.data.aimZ;
                    if (retaliating) {
                        ax = lx; ay = ly; az = lz + 0.25f;
                    }
                    ASP::SanitizeAimPoint(cx, cy, cz, target.heading, ax, ay, az);
                    int32_t aimSt = 7;
                    if (e.lastAimMode == ASP::Mode::Shoot) {
                        iv::GetScriptTaskStatus(e.handle, e.shootingAtPartner ? 0x39u : 0x24u, &aimSt);
                    }
                    else if (e.lastAimMode == ASP::Mode::Aim) iv::GetScriptTaskStatus(e.handle, 0x23u, &aimSt);
                    const bool aimDone    = (aimSt != 0 && aimSt != 1);
                    const bool aimShifted = retaliating != e.shootingAtPartner ||
                        (!retaliating && ASP::AimDirectionShifted(
                            cx, cy, cz, e.lastAimX, e.lastAimY, e.lastAimZ, ax, ay, az));
                    const auto aimAct     = ASP::Decide(e.lastAimMode, wantAimMode, aimDone, e.lastTaskMs, nowMs, aimShifted);
                    if (aimAct == ASP::Action::IssueShoot) {
                        e.lastTaskMs     = (nowMs != 0u) ? nowMs : 1u;
                        e.lastMoveTaskMs = 0;
                        e.lastAimMode    = ASP::Mode::Shoot;
                        e.lastAimX = ax; e.lastAimY = ay; e.lastAimZ = az;
                        if (retaliating) {
#if defined(GCIV_DEV_TELEMETRY)
                            if (!e.shootingAtPartner) GCIV_LOG("Combat: mission ped %u targets partner", e.netId);
#endif
                            iv::TaskShootAtChar(e.handle, localPed, ASP::kShootDurationMs, ASP::kShootModeFullAuto);
                        } else {
                            iv::TaskShootAtCoord(e.handle, ax, ay, az, ASP::kShootDurationMs, ASP::kShootModeFullAuto);
                        }
                        e.shootingAtPartner = retaliating;
                    } else if (aimAct == ASP::Action::IssueAim) {
                        e.lastTaskMs     = (nowMs != 0u) ? nowMs : 1u;
                        e.lastMoveTaskMs = 0;
                        e.lastAimMode    = ASP::Mode::Aim;
                        e.shootingAtPartner = false;
                        e.lastAimX = ax; e.lastAimY = ay; e.lastAimZ = az;
                        iv::TaskAimGunAtCoord(e.handle, ax, ay, az, ASP::kAimDurationMs);
                    }
                    if (d > 4.5f) {
                        float a = 1.0f - std::exp(-6.0f * dt);
                        iv::SetCharCoordinatesNoOffset(e.handle,
                                                       Math::Lerp(cx, target.posX, a),
                                                       Math::Lerp(cy, target.posY, a),
                                                       Math::Lerp(cz, target.posZ, a));
                    }
                } else {
                    const bool willWalk = (spd > 0.25f || d >= 0.60f);
                    if (e.lastAimMode != ASP::Mode::Idle) {
                        e.lastAimMode = ASP::Mode::Idle;
                        if (!willWalk) iv::ClearCharTasks(e.handle);
                    }
                    if (willWalk) {
                        uint32_t moveSpeed = 2u;
                        if ((e.data.flags & (NPF_IN_COMBAT | NPF_SHOOTING)) != 0 || spd > 2.3f || d > 2.8f) {
                            moveSpeed = 3u;
                        }
                        if (spd > 4.4f || d > 5.0f) {
                            moveSpeed = 4u;
                        }
                        float lead = (spd > 0.25f) ? 1.2f : 0.0f;
                        float gx = target.posX + e.data.velX * lead;
                        float gy = target.posY + e.data.velY * lead;
                        float gz = target.posZ;
                        float goalDelta = Math::Dist3D(gx, gy, gz, e.lastWalkGoalX, e.lastWalkGoalY, e.lastWalkGoalZ);
                        bool needTask = (e.lastMoveTaskMs == 0) ||
                                        (moveSpeed != e.lastWalkMode) ||
                                        (goalDelta > 1.8f && (nowMs - e.lastMoveTaskMs) >= 400u) ||
                                        ((nowMs - e.lastMoveTaskMs) >= 1300u);
                        if (needTask && RecoverIndoorWalk(e, nowMs, {cx, cy, cz}, spd)) {
                            ++it;
                            continue;
                        }
                        if (needTask) {
                            e.lastMoveTaskMs = nowMs;
                            e.lastWalkMode   = moveSpeed;
                            e.lastWalkGoalX  = gx;
                            e.lastWalkGoalY  = gy;
                            e.lastWalkGoalZ  = gz;
                            iv::TaskGoStraightToCoord(e.handle, gx, gy, gz, moveSpeed, 3500u);
                        }
                        if (d > 9.5f) {
                            float a = 1.0f - std::exp(-5.0f * dt);
                            iv::SetCharCoordinatesNoOffset(e.handle,
                                                           Math::Lerp(cx, target.posX, a),
                                                           Math::Lerp(cy, target.posY, a),
                                                           Math::Lerp(cz, target.posZ, a));
                        }
                    } else {
                        float hd = target.heading - ch;
                        while (hd > 180.0f) hd -= 360.0f;
                        while (hd < -180.0f) hd += 360.0f;
                        if (std::fabs(hd) > 14.0f) {
                            float a = 1.0f - std::exp(-8.0f * dt);
                            iv::SetCharHeading(e.handle, Math::LerpAngleDeg(ch, target.heading, a));
                        }
                    }
                }
            }

            ++it;
        }
    }

    static void FollowSeatChange(SyncedPedEntry& e, iv::Vehicle car, iv::Ped localPed, uint32_t nowMs) {
        const int seat = e.data.seatIndex;
        bool empty = false, wanted = false;
        if (seat < 0) {
            iv::Ped driver = 0;
            iv::Vehicle localUsing = 0;
            iv::GetDriverOfCar(car, &driver);
            iv::GetCarCharIsUsing(localPed, &localUsing);
            empty = !iv::DoesCharExist(driver);
            wanted = localUsing == car && !iv::IsCharSittingInCar(localPed, car);
        } else {
            uint32_t seats = 0;
            iv::GetMaximumNumberOfPassengers(car, &seats);
            empty = static_cast<uint32_t>(seat) < seats && iv::IsCarPassengerSeatFree(car, static_cast<uint32_t>(seat));
        }
        if (!policy::VehicleSeatPolicy::ChangeSeat(iv::IsCharSittingInCar(e.handle, car), empty, wanted,
                                                   e.seatChangeMs, nowMs)) return;
        e.seatChangeMs = (nowMs != 0u) ? nowMs : 1u;
        float x = 0, y = 0, z = 0;
        iv::GetCarCoordinates(car, &x, &y, &z);
        iv::WarpCharFromCarToCoord(e.handle, x, y, z + 1.5f);
        if (seat < 0) iv::WarpCharIntoCar(e.handle, car);
        else iv::WarpCharIntoCarAsPassenger(e.handle, car, static_cast<uint32_t>(seat));
        GCIV_LOG("PedSeat: net=%u moved to seat %d of car net=%u", e.netId, seat, e.data.vehNetId);
    }

    static void SetSeatedCollisionProof(SyncedPedEntry& e, bool seated, bool ragdollOrTail) {
        const bool want = policy::PedCombatPolicy::WantCollisionProof(seated, ragdollOrTail);
        if (e.collisionProof == want) return;
        e.collisionProof = want;
        iv::SetCharProofs(e.handle, false, false, false, want, false);
    }

    static void CapturePartnerHit(SyncedPedEntry& e, iv::Ped localPed, uint32_t nowMs, NetClient& net) {
        if (e.lastKnownDead) return;
        uint32_t hp = 0;
        iv::GetCharHealth(e.handle, &hp);
        const bool dead = iv::IsCharDead(e.handle);
        const bool localDamage = iv::HasCharBeenDamagedByChar(e.handle, localPed, false);
        const auto hit = policy::PedCombatPolicy::CaptureHit(e.lastKnownHealth, hp, e.lastKnownDead,
                                                             dead, localDamage);
#if defined(GCIV_DEV_TELEMETRY)
        if (!localDamage && !e.lastKnownDead && (hp < e.lastKnownHealth || dead) &&
            policy::PedCombatPolicy::ShouldLogUnattributed(e.lastUnattributedLogMs, nowMs)) {
            e.lastUnattributedLogMs = nowMs ? nowMs : 1u;
            GCIV_LOG("Combat: replica net=%u hp %u->%u dead=%d not attributed to local player "
                     "(ragdoll=%d air=%d inCar=%d sinceLocalHit=%ums hostFlags=0x%X)",
                     e.netId, e.lastKnownHealth, hp, dead ? 1 : 0, iv::IsPedRagdoll(e.handle) ? 1 : 0,
                     iv::IsCharInAir(e.handle) ? 1 : 0, iv::IsCharInAnyCar(e.handle) ? 1 : 0,
                     e.lastLocalHitMs ? nowMs - e.lastLocalHitMs : 0u, static_cast<unsigned>(e.data.flags));
        }
#endif
        e.lastKnownHealth = hp;
        e.lastKnownDead = dead;
        if (localDamage) iv::ClearCharLastDamageEntity(e.handle);
        const bool followKill = !hit.damage &&
            policy::PedCombatPolicy::ShouldEscalateKill(dead, e.lastLocalHitMs, e.lethalHitMs, nowMs);
        if (!hit.damage && !followKill) return;
        const uint32_t sentDamage = followKill ? 1u : hit.damage;
        const bool sentLethal = followKill || hit.lethal;

        EntityDamagePayload dmg{};
        dmg.attackerPlayerId = net.GetLocalPlayerId();
        dmg.targetNetId = e.netId;
        iv::GetCurrentCharWeapon(localPed, &dmg.weaponHash);
        dmg.damage = static_cast<int16_t>(sentDamage);
        dmg.isHeadshot = sentLethal ? 1 : 0;
        net.SendReliable(MsgType::EntityDamage, dmg);
        const uint32_t stamp = nowMs != 0 ? nowMs : 1u;
        e.lastLocalHitMs = stamp;
        if (sentLethal) e.lethalHitMs = stamp;
        e.hitReactUntilMs = nowMs + policy::PedCombatPolicy::kHitHoldMs;
        e.lastMoveTaskMs = e.hitReactUntilMs;
#if defined(GCIV_DEV_TELEMETRY)
        GCIV_LOG("Combat: local hit net=%u hp=%u damage=%u lethal=%d%s", e.netId, hp,
                 sentDamage, sentLethal ? 1 : 0, followKill ? " (kill follow-up)" : "");
#endif
    }

    // Delete every spawned synced ped via SafeDeletePed so seated NPCs vacate cars
    // and every handle reclaims its CScriptEntities (0x012BD0C4) slot!
    void ResetAll() {
        for (auto& kv : partnerPeds_) {
            if (kv.second.streamingModel != 0) {
                iv::MarkModelAsNoLongerNeeded(kv.second.streamingModel);
                kv.second.streamingModel = 0;
            }
            if (kv.second.handle != 0) {
                SafeDeletePed(kv.second.handle);
            }
        }
        partnerPeds_.clear();
        hostPedHandleToNet_.clear();
        hostPedNetToHandle_.clear();
        hostVehSeatPedNet_.clear();
        hostPedLastShotMs_.clear();
        hostHurtByMs_.clear();
        gonePeds_.clear();
        markedPeds_.clear();
        outfitComponent_ = 0;
        outfitSource_ = 0;
    }

    // --- Accessors used by WorldSync / telemetry ---
    size_t Count(bool isHost) const {
        return isHost ? hostPedNetToHandle_.size() : partnerPeds_.size();
    }

    const std::unordered_map<uint32_t, SyncedPedEntry>& PartnerPeds() const { return partnerPeds_; }
    // Partner: true when `ped` is the local copy of a Host ped (a few dozen entries at most).
    bool IsReplica(iv::Ped ped) const {
        if (ped == 0) return false;
        for (const auto& kv : partnerPeds_) {
            if (kv.second.handle == ped) return true;
        }
        return false;
    }
    // Partner: when the Host last reported this replica as fighting (its own AI here is quiet); 0 = never.
    uint32_t ReplicaLastCombatMs(iv::Ped ped) const {
        for (const auto& kv : partnerPeds_) {
            if (kv.second.handle == ped) return kv.second.lastCombatMs;
        }
        return 0;
    }
    const std::unordered_map<iv::Ped, uint32_t>& HostPedHandleToNet() const { return hostPedHandleToNet_; }
    const std::unordered_map<uint32_t, iv::Ped>& HostPedNetToHandle() const { return hostPedNetToHandle_; }

private:
    uint32_t lastRoomCheckMs_ = 0;

    static bool RecoverIndoorWalk(SyncedPedEntry& e, uint32_t now,
                                  policy::IndoorWalkRetry::Point here, float speed) {
        const auto& d = e.data;
        if (!(d.flags & NPF_MISSION_PED) || (d.flags & (NPF_IN_VEHICLE | NPF_DEAD |
                NPF_RAGDOLL | NPF_IN_COMBAT | NPF_SHOOTING)) || speed > 0.25f || !e.lastMoveTaskMs) {
            e.walkRetry = {};
            return false;
        }
        if (!e.walkRetry.Stalled(now, now - e.lastRecvMs, here, {d.posX, d.posY, d.posZ}))
            return false;

        uint32_t interior = 0, destination = 0;
        iv::GetInteriorFromChar(e.handle, &interior);
        if (!interior || iv::IsCharInAnyCar(e.handle)) return false;
        iv::GetInteriorAtCoords(d.posX, d.posY, d.posZ, &destination);
#if defined(GCIV_DEV_TELEMETRY)
        GCIV_LOG("IndoorWalk: model=%08X age=%u flags=%X target=(%.2f,%.2f,%.2f) interior=%u destination=%u",
                 d.modelHash, now - e.lastRecvMs, d.flags, d.posX, d.posY, d.posZ, interior, destination);
#endif
        if (destination != interior) return false;
        iv::ClearCharTasks(e.handle);
        iv::SetCharCoordinatesNoOffset(e.handle, d.posX, d.posY, d.posZ);
        iv::SetCharHeading(e.handle, d.heading);
        e.lastMoveTaskMs = 0;
        return true;
    }

    static void CheckMissionRoom(SyncedPedEntry& e, float x, float y, float z,
                                 uint32_t interior, uint32_t key) {
        using Policy = policy::PedRegroupPolicy;
        const auto& d = e.data;
        uint32_t targetInterior = 0;
        if (key && Policy::NearMissionPed((d.flags & NPF_MISSION_PED) != 0,
                (d.flags & NPF_IN_VEHICLE) != 0, Math::Dist3D(x, y, z, d.posX, d.posY, d.posZ),
                d.posZ - z)) {
            iv::GetInteriorAtCoords(d.posX, d.posY, d.posZ, &targetInterior);
        } else if (!e.assignedRoom) {
            return;
        }
        const uint32_t current = iv::GetCharRoomKey(e.handle);
        const auto action = Policy::Room(e.assignedRoom, current, key, interior, targetInterior);
        if (action == Policy::RoomAction::Bind) {
            iv::SetCharRoomKey(e.handle, key);
            e.assignedRoom = key;
        } else if (action == Policy::RoomAction::Clear) {
            iv::Call<void>(0x405B16CFu, e.handle); // CLEAR_ROOM_FOR_CHAR
            e.assignedRoom = 0;
        } else if (current != e.assignedRoom) {
            e.assignedRoom = 0;
        }
    }

    static void SampleOutfit(iv::Ped ped, uint32_t component, uint8_t (&sample)[3]) {
        const uint32_t drawable = iv::GetCharDrawableVariation(ped, component);
        const uint32_t texture = iv::GetCharTextureVariation(ped, component);
        if (drawable > UINT8_MAX || texture > UINT8_MAX) return;
        sample[0] = static_cast<uint8_t>(component + 1u);
        sample[1] = static_cast<uint8_t>(drawable);
        sample[2] = static_cast<uint8_t>(texture);
    }

    static void ApplyOutfit(SyncedPedEntry& entry) {
        if ((entry.data.flags & NPF_MISSION_PED) == 0) return;
        for (uint32_t index = 0; index < policy::MissionPedOutfit::kComponentCount; ++index) {
            const auto* part = entry.outfit.Pending(entry.data.modelHash, index);
            if (!part) continue;
            uint32_t model = 0;
            iv::GetCharModel(entry.handle, &model);
            if (model != entry.data.modelHash) return;
            entry.outfit.MarkApplied(index);
            if (part->drawable >= iv::GetNumberOfCharDrawableVariations(entry.handle, index)) continue;
            const uint32_t textures = iv::GetNumberOfCharTextureVariations(entry.handle, index, part->drawable);
            if (part->texture >= std::max(1u, textures)) continue;
            iv::SetCharComponentVariation(entry.handle, index, part->drawable, part->texture);
        }
    }

    struct HostSeatNetSlot {
        uint32_t netId      = 0;
        uint32_t lastUsedMs = 0;
    };

    uint32_t AllocateHostPedNetId(iv::Ped ped, uint32_t vehNet, int8_t seat,
                                  bool isMission, uint32_t nowMs) {
        auto it = hostPedHandleToNet_.find(ped);
        if (it != hostPedHandleToNet_.end()) {
            if (!isMission) {
                uint64_t key = policy::VehiclePedSeatPolicy::MakeSeatKey(vehNet, seat);
                if (key != 0ull) hostVehSeatPedNet_[key] = { it->second, nowMs };
            }
            return it->second;
        }
        uint32_t id = 0u;
        uint64_t key = policy::VehiclePedSeatPolicy::MakeSeatKey(vehNet, seat);
        if (key != 0ull) {
            auto sit = hostVehSeatPedNet_.find(key);
            uint32_t prevNet = (sit != hostVehSeatPedNet_.end()) ? sit->second.netId : 0u;
            bool prevAlive = (prevNet != 0u) && (hostPedNetToHandle_.find(prevNet) != hostPedNetToHandle_.end());
            if (policy::VehiclePedSeatPolicy::ShouldHostReuseSeatNetId(
                    isMission, vehNet, seat, prevNet, prevAlive)) {
                id = prevNet;
            }
        }
        if (id == 0u) {
            id = hooks_.allocNetId ? hooks_.allocNetId() : 0u;
        }
        hostPedHandleToNet_[ped] = id;
        hostPedNetToHandle_[id]  = ped;
        if (!isMission && key != 0ull) {
            hostVehSeatPedNet_[key] = { id, nowMs };
        }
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
    std::unordered_map<uint64_t, HostSeatNetSlot> hostVehSeatPedNet_;
    std::unordered_map<iv::Ped, uint32_t>         hostPedLastShotMs_;
    std::unordered_map<iv::Ped, uint32_t>         hostHurtByMs_;
    std::unordered_map<iv::Ped, policy::PedCombatPolicy::Mark> markedPeds_;
    std::vector<uint32_t>                         gonePeds_; // Host: not yet told to the Partner
    uint32_t                                      markedPedsMs_ = 0;
    std::vector<iv::Ped>                         tmpPeds_;
    uint32_t                                     lastAnyPedBatchRecvMs_ = 0;
    uint32_t                                     outfitComponent_ = 0;
    uint32_t                                     outfitSource_ = 0;
};

} // namespace gciv