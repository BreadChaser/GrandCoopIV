#pragma once

// Synced vehicle subsystem, extracted from world_sync.hpp so both stay
// reviewable: Host-side vehicle scanning/batching, door/window damage polling
// plus Partner-side synced vehicle spawning, interpolation, damage/fire apply
// and Partner-driven upstream sync.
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
    uint8_t           lastAppliedOpenDoorMask = 0;
    uint8_t           lastBrokenWindowMask = 0;
    ext::VehiclePoseRing poses;
};

class VehicleSyncHelper {
public:
    struct Hooks {
        std::function<uint32_t()> allocNetId;
        std::function<void(std::vector<policy::EntityPriorityRanker::PlayerAnchor>&)> collectAnchors;
        std::function<bool()> hasRemotePlayers;
        std::function<void(float, float, float, uint32_t)> suppressExplosionAt;
        telem::DeepCounters* deepCounters = nullptr;
    };

    void Configure(Hooks hooks) { hooks_ = std::move(hooks); }

    // --- Net-id allocation for Host-owned vehicles ---
    uint32_t AllocateHostVehNetId(iv::Vehicle veh) {
        auto it = hostVehHandleToNet_.find(veh);
        if (it != hostVehHandleToNet_.end()) return it->second;
        uint32_t id = hooks_.allocNetId ? hooks_.allocNetId() : 0u;
        hostVehHandleToNet_[veh] = id;
        hostVehNetToHandle_[id]  = veh;
        return id;
    }

    // Register a Host-spawned Wingman vehicle so it gets prioritized in VehicleBatch
    uint32_t RegisterWingmanVehicle(iv::Vehicle veh, uint32_t ownerPlayerId) {
        if (!iv::DoesVehicleExist(veh)) return 0;
        uint32_t netId = AllocateHostVehNetId(veh);
        hostVehOwners_[netId] = ownerPlayerId;
        hostWingmanNets_.insert(netId);
        return netId;
    }

    // --- Handle <-> netId lookups (PartnerRide, HudMenu, telemetry) ---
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

    uint32_t NetIdForHostHandle(iv::Vehicle veh) const {
        auto it = hostVehHandleToNet_.find(veh);
        return (it != hostVehHandleToNet_.end()) ? it->second : 0u;
    }

    // --- Incoming VehicleBatch ---
    void OnVehicleBatch(const VehicleBatchPayload& batch, uint32_t senderId, uint32_t localId,
                        bool isHost, uint32_t nowMs, bool partnerInCutscene) {
        uint8_t cnt = std::min<uint8_t>(batch.count, MAX_VEHICLES_PER_BATCH);

        if (isHost) {
            // Host accepts non-snapshot updates ONLY for Partner-owned vehicles (Wingman / Partner-driven cars)
            if (batch.isFullSnapshot != 0 || senderId == localId) return;
            for (uint8_t i = 0; i < cnt; ++i) {
                SyncedVehicleData vd{};
                if (!SanitizeVehicleEntry(batch.vehicles[i], vd)) continue;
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
            SyncedVehicleData vd{};
            if (!SanitizeVehicleEntry(batch.vehicles[i], vd)) continue;
            if (vd.netId == 0) continue;
            if (partnerInCutscene && partnerVehicles_.find(vd.netId) == partnerVehicles_.end()) continue;
            auto& entry = partnerVehicles_[vd.netId];
            entry.netId      = vd.netId;
            entry.data       = vd;
            entry.lastRecvMs = nowMs;
            PushVehiclePose(entry, vd, nowMs);
        }
    }

    // --- Partner: @SYS:VDO: open/shut door mask apply ---
    void ApplySysDoorMask(uint32_t vehNetId, uint32_t maskHex) {
        auto it = partnerVehicles_.find(vehNetId);
        if (it == partnerVehicles_.end() || !iv::DoesVehicleExist(it->second.handle)) return;
        iv::Ped me = iv::GetLocalPlayerPed();
        iv::Vehicle localVeh = 0;
        if (iv::DoesCharExist(me) && iv::IsCharInAnyCar(me)) {
            iv::StoreCarCharIsInNoSave(me, &localVeh);
        }
        if (it->second.handle != localVeh) {
            uint8_t curMask = static_cast<uint8_t>(maskHex & 0x3Fu);
            uint8_t toOpen  = policy::VehicleDoorOpenPolicy::DiffToOpen(
                it->second.lastAppliedOpenDoorMask, curMask);
            uint8_t toShut  = policy::VehicleDoorOpenPolicy::DiffToShut(
                it->second.lastAppliedOpenDoorMask, curMask);
            for (uint32_t d = 0; d < 6u; ++d) {
                if ((toOpen & (1u << d)) != 0) iv::OpenCarDoor(it->second.handle, d);
                else if ((toShut & (1u << d)) != 0) iv::ShutCarDoor(it->second.handle, d);
            }
            it->second.lastAppliedOpenDoorMask = curMask;
        }
    }

    // --- Partner: @SYS:VWN: shattered window mask apply ---
    void ApplySysWindowMask(uint32_t vehNetId, uint32_t maskHex) {
        auto it = partnerVehicles_.find(vehNetId);
        if (it == partnerVehicles_.end() || !iv::DoesVehicleExist(it->second.handle)) return;
        uint8_t broken = static_cast<uint8_t>(maskHex & policy::VehicleWindowPolicy::kAllWindowsMask);
        for (uint32_t w = 0; w < policy::VehicleWindowPolicy::kMaxWindowCount; ++w) {
            if ((broken & (1u << w)) != 0 && iv::IsVehWindowIntact(it->second.handle, w)) {
                iv::SmashCarWindow(it->second.handle, w);
            }
        }
        it->second.lastBrokenWindowMask = broken;
    }

    // --- HOST: open/shut car door/hood/trunk sync (throttled 700ms, closest 6 vehicles within 65m) ---
    void PollHostVehicleOpenDoors(uint32_t nowMs, float hx, float hy, float hz, NetClient& net) {
        if (!net.IsConnected() || NoRemotePlayers()) return;
        if (lastOpenDoorPollMs_ != 0 && (nowMs - lastOpenDoorPollMs_) < 700u) return;
        lastOpenDoorPollMs_ = nowMs;

        struct NearVeh { uint32_t netId; iv::Vehicle h; float dSq; };
        std::vector<NearVeh> nearVehs;
        nearVehs.reserve(hostVehNetToHandle_.size());
        for (const auto& kv : hostVehNetToHandle_) {
            if (!iv::DoesVehicleExist(kv.second)) continue;
            float vx = 0, vy = 0, vz = 0;
            iv::GetCarCoordinates(kv.second, &vx, &vy, &vz);
            float dSq = Math::DistSq3D(hx, hy, hz, vx, vy, vz);
            if (dSq <= 65.0f * 65.0f) nearVehs.push_back({ kv.first, kv.second, dSq });
        }
        std::sort(nearVehs.begin(), nearVehs.end(), [](const NearVeh& a, const NearVeh& b) { return a.dSq < b.dSq; });
        size_t limit = std::min<size_t>(nearVehs.size(), 6u);
        for (size_t i = 0; i < limit; ++i) {
            uint8_t mask = 0;
            for (int d = 0; d < 6; ++d) {
                if (iv::IsCarDoorFullyOpen(nearVehs[i].h, d)) mask |= static_cast<uint8_t>(1u << d);
            }
            auto it = hostVehOpenDoorMask_.find(nearVehs[i].netId);
            if ((it == hostVehOpenDoorMask_.end() && mask != 0) ||
                (it != hostVehOpenDoorMask_.end() && it->second != mask)) {
                hostVehOpenDoorMask_[nearVehs[i].netId] = mask;
                CoopCmdPayload cmd{};
                cmd.kind  = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
                cmd.netId = nearVehs[i].netId;
                std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:VDO:%u:%X",
                              nearVehs[i].netId, static_cast<unsigned>(mask));
                net.SendReliable(MsgType::CoopCmd, cmd);
            }
        }
    }

    // --- HOST: shattered vehicle window sync (throttled 350ms, closest 6 vehicles within 65m) ---
    void PollHostVehicleWindows(uint32_t nowMs, float hx, float hy, float hz, NetClient& net) {
        if (!net.IsConnected() || NoRemotePlayers()) return;
        if (lastWindowPollMs_ != 0 && (nowMs - lastWindowPollMs_) < 350u) return;
        lastWindowPollMs_ = nowMs;

        struct NearVeh { uint32_t netId; iv::Vehicle h; float dSq; };
        std::vector<NearVeh> nearVehs;
        nearVehs.reserve(hostVehNetToHandle_.size());
        for (const auto& kv : hostVehNetToHandle_) {
            if (!iv::DoesVehicleExist(kv.second)) continue;
            float vx = 0, vy = 0, vz = 0;
            iv::GetCarCoordinates(kv.second, &vx, &vy, &vz);
            float dSq = Math::DistSq3D(hx, hy, hz, vx, vy, vz);
            if (dSq <= 65.0f * 65.0f) nearVehs.push_back({ kv.first, kv.second, dSq });
        }
        std::sort(nearVehs.begin(), nearVehs.end(), [](const NearVeh& a, const NearVeh& b) { return a.dSq < b.dSq; });
        size_t limit = std::min<size_t>(nearVehs.size(), 6u);
        for (size_t i = 0; i < limit; ++i) {
            uint8_t broken = 0;
            for (uint32_t w = 0; w < policy::VehicleWindowPolicy::kMaxWindowCount; ++w) {
                if (!iv::IsVehWindowIntact(nearVehs[i].h, w)) broken |= static_cast<uint8_t>(1u << w);
            }
            auto it = hostVehWindowMask_.find(nearVehs[i].netId);
            uint8_t prev = (it != hostVehWindowMask_.end()) ? it->second : 0;
            uint8_t newly = policy::VehicleWindowPolicy::DiffNewlySmashed(prev, broken);
            hostVehWindowMask_[nearVehs[i].netId] = broken;
            if (newly != 0) {
                CoopCmdPayload cmd{};
                cmd.kind  = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
                cmd.netId = nearVehs[i].netId;
                std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:VWN:%u:%X",
                              nearVehs[i].netId, static_cast<unsigned>(broken));
                net.SendReliable(MsgType::CoopCmd, cmd);
            }
        }
    }

    // --- HOST: broadcast the prioritized authoritative vehicle batch ---
    void SendHostVehicleBatch(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
        // Prune dead/deleted handles from Host maps
        for (auto it = hostVehHandleToNet_.begin(); it != hostVehHandleToNet_.end();) {
            if (!iv::DoesVehicleExist(it->first)) {
                hostVehNetToHandle_.erase(it->second);
                hostVehOwners_.erase(it->second);
                hostWingmanNets_.erase(it->second);
                hostVehOpenDoorMask_.erase(it->second);
                hostVehWindowMask_.erase(it->second);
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
        if (hooks_.collectAnchors) hooks_.collectAnchors(anchors);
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

    // --- PARTNER: smooth synced vehicle update (spawning, interpolation, damage/fire) ---
    void UpdateSyncedVehiclesKinematics(uint32_t nowMs, float dt, iv::Ped localPed,
                                        uint32_t localId, bool isHost) {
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
                        hostVehWindowMask_.erase(e.netId);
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
                        ++Dc().modelTimeouts;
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
                    ++Dc().spawnFailures;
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
                    e.lastBrokenWindowMask    = 0;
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
                if (hooks_.suppressExplosionAt) hooks_.suppressExplosionAt(cx, cy, cz, nowMs);
                iv::ExplodeCar(e.handle, true, false);
            }

            ++it;
        }
    }

    // --- PARTNER: throttled upstream sync of the car the local player drives ---
    void MaybeSendPartnerDrivenVehicle(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
        if (nowMs - lastPartnerVehSendMs_ >= 50) {
            lastPartnerVehSendMs_ = nowMs;
            SendPartnerDrivenVehicle(nowMs, localPed, net);
        }
    }

    // --- PARTNER: detect damage the local player dealt to synced vehicles ---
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

    // Delete every spawned synced vehicle and clear all vehicle state (session reset).
    void ResetAll() {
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
        hostVehHandleToNet_.clear();
        hostVehNetToHandle_.clear();
        hostVehOwners_.clear();
        hostVehKinPrev_.clear();
        hostVehOpenDoorMask_.clear();
        lastOpenDoorPollMs_ = 0;
        hostVehWindowMask_.clear();
        lastWindowPollMs_ = 0;
        hostWingmanNets_.clear();
        partnerDrivenNets_.clear();
    }

    // --- Accessors used by WorldSync / telemetry ---
    size_t Count(bool isHost) const {
        return isHost ? hostVehNetToHandle_.size() : partnerVehicles_.size();
    }

    const std::unordered_map<uint32_t, SyncedVehicleEntry>& PartnerVehicles() const { return partnerVehicles_; }
    const std::unordered_map<uint32_t, iv::Vehicle>& HostVehNetToHandle() const { return hostVehNetToHandle_; }

private:
    struct HostVehKinPrev {
        float    lastHeading = 0.0f;
        float    lastSpeed   = 0.0f;
        uint32_t lastMs      = 0;
    };

    bool NoRemotePlayers() const {
        return hooks_.hasRemotePlayers ? hooks_.hasRemotePlayers() : true;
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

    // Sanitize an incoming wire vehicle entry; false means "drop this entry".
    static bool SanitizeVehicleEntry(const SyncedVehicleData& in, SyncedVehicleData& out) {
        out = in;
        if (!policy::WireSanitizer::IsValidWorldPos(out.posX, out.posY, out.posZ)) return false;
        if (!policy::WireSanitizer::IsValidVelocity(out.velX, out.velY, out.velZ)) {
            out.velX = 0.0f; out.velY = 0.0f; out.velZ = 0.0f;
        }
        policy::WireSanitizer::SanitizeQuat(out.qx, out.qy, out.qz, out.qw);
        out.steerAngle   = policy::WireSanitizer::SanitizeFinite(out.steerAngle, 0.0f, -1.0f, 1.0f);
        out.engineHealth = policy::WireSanitizer::SanitizeFinite(out.engineHealth, 1000.0f, -4000.0f, 1000.0f);
        return true;
    }

    telem::DeepCounters& Dc() {
        return hooks_.deepCounters ? *hooks_.deepCounters : fallbackCounters_;
    }

    Hooks hooks_;
    telem::DeepCounters fallbackCounters_{};

    std::unordered_map<uint32_t, SyncedVehicleEntry> partnerVehicles_;
    std::unordered_map<iv::Vehicle, uint32_t>        hostVehHandleToNet_;
    std::unordered_map<uint32_t, iv::Vehicle>        hostVehNetToHandle_;
    std::unordered_map<uint32_t, uint32_t>           hostVehOwners_;
    std::unordered_map<iv::Vehicle, HostVehKinPrev>  hostVehKinPrev_;
    std::unordered_set<uint32_t>                     hostWingmanNets_;
    std::unordered_map<iv::Vehicle, uint32_t>        partnerDrivenNets_;
    std::unordered_map<uint32_t, uint8_t>            hostVehOpenDoorMask_;
    uint32_t                                         lastOpenDoorPollMs_ = 0;
    std::unordered_map<uint32_t, uint8_t>            hostVehWindowMask_;
    uint32_t                                         lastWindowPollMs_ = 0;

    std::vector<iv::Vehicle> tmpVehs_;
    uint32_t                 nextPartnerVehSeq_   = 1;
    uint32_t                 lastPartnerVehSendMs_ = 0;
    uint32_t                 lastAnyVehBatchRecvMs_ = 0;
};

} // namespace gciv