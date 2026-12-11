#pragma once

// Host/Partner sync for script-created mission objects and mission pickups.
// Extracted from ScriptEnvSync to keep that class focused on native capture;
// owns all object/pickup records, streaming state and relay command parsing.

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

namespace gciv {

class ScriptObjPickupSync {
public:
    static constexpr size_t kMaxHostObjects    = 40;
    static constexpr size_t kMaxPartnerObjects = 44;
    static constexpr size_t kMaxHostPickups    = 32;
    static constexpr size_t kMaxPartnerPickups = 36;
    static constexpr uint32_t kPollIntervalMs = 650;
    static constexpr float    kPartnerSpawnDistM = 210.0f;
    static constexpr uint32_t kModelStreamTimeoutMs = 8000;

    // ---- Host side: mission objects ----
    void OnHostObjCreate(NetClient& net, uint32_t model, uint32_t handle,
                         float x, float y, float z, bool noOffset,
                         float lx, float ly, float lz) {
        iv::Object h = static_cast<iv::Object>(handle);
        if (h == 0 || model == 0 || !iv::DoesObjectExist(h)) return;
        if (model == iv::Joaat("cj_mobile_handset_1") ||
            model == iv::Joaat("cj_mobile_handset_2")) return;
        if (!policy::ScriptObjectSyncPolicy::ShouldReplicateObject(
                model, x, y, z, lx, ly, lz, iv::GetMissionFlag())) {
            return;
        }
        if (hostObjHandleToId_.count(h)) return;
        if (activeHostObjects_.size() >= kMaxHostObjects) {
            auto oldest = activeHostObjects_.begin();
            hostObjHandleToId_.erase(oldest->second.handle);
            char dbuf[32];
            std::snprintf(dbuf, sizeof(dbuf), "OBJ-:%u", oldest->first);
            SendSysCmd(net, 0, dbuf, lx, ly, lz, 0, oldest->first);
            activeHostObjects_.erase(oldest);
        }
        float heading = 0.0f;
        iv::GetObjectHeading(h, &heading);
        uint32_t oid = nextHostObjId_++;
        HostObjRecord rec{};
        rec.handle   = h;
        rec.model    = model;
        rec.x = x; rec.y = y; rec.z = z;
        rec.noOffset = noOffset;
        rec.heading  = heading;
        activeHostObjects_[oid] = rec;
        hostObjHandleToId_[h]   = oid;
        char buf[52];
        std::snprintf(buf, sizeof(buf), "OBJ+:%u:%X:%u:%d", oid, model,
                      noOffset ? 1u : 0u, HeadingDeg(heading));
        SendSysCmd(net, 0, buf, x, y, z, 0, oid);
    }

    void OnHostObjDelete(NetClient& net, uint32_t handle, float lx, float ly, float lz) {
        iv::Object h = static_cast<iv::Object>(handle);
        auto hit = hostObjHandleToId_.find(h);
        if (hit == hostObjHandleToId_.end()) return;
        uint32_t oid = hit->second;
        hostObjHandleToId_.erase(hit);
        activeHostObjects_.erase(oid);
        char dbuf[32];
        std::snprintf(dbuf, sizeof(dbuf), "OBJ-:%u", oid);
        SendSysCmd(net, 0, dbuf, lx, ly, lz, 0, oid);
    }

    void PollHostObjects(uint32_t nowMs, NetClient& net, float lx, float ly, float lz) {
        if (!net.IsConnected() || activeHostObjects_.empty()) return;
        if (lastObjPollMs_ != 0 && (nowMs - lastObjPollMs_) < kPollIntervalMs) return;
        lastObjPollMs_ = nowMs;
        for (auto it = activeHostObjects_.begin(); it != activeHostObjects_.end(); ) {
            HostObjRecord& rec = it->second;
            if (!iv::DoesObjectExist(rec.handle)) {
                uint32_t oid = it->first;
                hostObjHandleToId_.erase(rec.handle);
                it = activeHostObjects_.erase(it);
                char dbuf[32];
                std::snprintf(dbuf, sizeof(dbuf), "OBJ-:%u", oid);
                SendSysCmd(net, 0, dbuf, lx, ly, lz, 0, oid);
                continue;
            }
            float nx = 0, ny = 0, nz = 0;
            iv::GetObjectCoordinates(rec.handle, &nx, &ny, &nz);
            float nh = 0.0f;
            iv::GetObjectHeading(rec.handle, &nh);
            bool moved = policy::ScriptObjectSyncPolicy::HasMovedEnough(rec.x, rec.y, rec.z, nx, ny, nz);
            bool turned = policy::ScriptObjectSyncPolicy::HasHeadingChangedEnough(rec.heading, nh);
            if (moved || turned) {
                rec.x = nx; rec.y = ny; rec.z = nz;
                rec.heading = nh;
                char buf[32];
                std::snprintf(buf, sizeof(buf), "OBJM:%u:%d", it->first, HeadingDeg(nh));
                SendSysCmd(net, 0, buf, nx, ny, nz, 0, it->first);
            }
            ++it;
        }
    }

    // ---- Host side: mission pickups ----
    void OnHostPickupCreate(NetClient& net, uint32_t model, uint32_t handle,
                            float x, float y, float z, uint32_t ptype,
                            float lx, float ly, float lz) {
        iv::Pickup h = static_cast<iv::Pickup>(handle);
        if (h == 0 || model == 0) return;
        if (!policy::ScriptObjectSyncPolicy::ShouldReplicateObject(
                model, x, y, z, lx, ly, lz, iv::GetMissionFlag())) {
            return;
        }
        if (hostPickupHandleToId_.count(h)) return;
        if (activeHostPickups_.size() >= kMaxHostPickups) {
            auto oldest = activeHostPickups_.begin();
            hostPickupHandleToId_.erase(oldest->second.handle);
            char dbuf[32];
            std::snprintf(dbuf, sizeof(dbuf), "PKP-:%u", oldest->first);
            SendSysCmd(net, 0, dbuf, lx, ly, lz, 0, oldest->first);
            activeHostPickups_.erase(oldest);
        }
        uint32_t pid = nextHostPickupId_++;
        HostPickupRecord rec{};
        rec.handle = h;
        rec.model  = model;
        rec.type   = ptype;
        rec.x = x; rec.y = y; rec.z = z;
        activeHostPickups_[pid] = rec;
        hostPickupHandleToId_[h] = pid;
        char buf[52];
        std::snprintf(buf, sizeof(buf), "PKP+:%u:%X:%u", pid, model, ptype);
        SendSysCmd(net, 0, buf, x, y, z, 0, pid);
    }

    void OnHostPickupRemove(NetClient& net, uint32_t handle, float lx, float ly, float lz) {
        iv::Pickup h = static_cast<iv::Pickup>(handle);
        auto hit = hostPickupHandleToId_.find(h);
        if (hit == hostPickupHandleToId_.end()) return;
        uint32_t pid = hit->second;
        hostPickupHandleToId_.erase(hit);
        activeHostPickups_.erase(pid);
        char dbuf[32];
        std::snprintf(dbuf, sizeof(dbuf), "PKP-:%u", pid);
        SendSysCmd(net, 0, dbuf, lx, ly, lz, 0, pid);
    }

    void PollHostPickups(uint32_t nowMs, NetClient& net, float lx, float ly, float lz) {
        if (!net.IsConnected() || activeHostPickups_.empty()) return;
        if (lastPickupPollMs_ != 0 && (nowMs - lastPickupPollMs_) < kPollIntervalMs) return;
        lastPickupPollMs_ = nowMs;
        for (auto it = activeHostPickups_.begin(); it != activeHostPickups_.end(); ) {
            if (!iv::DoesPickupExist(it->second.handle) || iv::HasPickupBeenCollected(it->second.handle)) {
                uint32_t pid = it->first;
                hostPickupHandleToId_.erase(it->second.handle);
                it = activeHostPickups_.erase(it);
                char dbuf[32];
                std::snprintf(dbuf, sizeof(dbuf), "PKP-:%u", pid);
                SendSysCmd(net, 0, dbuf, lx, ly, lz, 0, pid);
            } else {
                ++it;
            }
        }
    }

    void ReplayToPartners(NetClient& net, uint32_t targetPlayerId) {
        for (const auto& kv : activeHostObjects_) {
            const HostObjRecord& rec = kv.second;
            if (!iv::DoesObjectExist(rec.handle)) continue;
            char buf[52];
            std::snprintf(buf, sizeof(buf), "OBJ+:%u:%X:%u:%d", kv.first, rec.model,
                          rec.noOffset ? 1u : 0u, HeadingDeg(rec.heading));
            SendSysCmd(net, targetPlayerId, buf, rec.x, rec.y, rec.z, 0, kv.first);
        }
        for (const auto& kv : activeHostPickups_) {
            const HostPickupRecord& rec = kv.second;
            if (!iv::DoesPickupExist(rec.handle) || iv::HasPickupBeenCollected(rec.handle)) continue;
            char buf[52];
            std::snprintf(buf, sizeof(buf), "PKP+:%u:%X:%u", kv.first, rec.model, rec.type);
            SendSysCmd(net, targetPlayerId, buf, rec.x, rec.y, rec.z, 0, kv.first);
        }
    }

    // ---- Partner side ----
    // Returns true when cmdStr was an object/pickup command handled here.
    bool ApplyPartner(const char* cmdStr, const CoopCmdPayload& cmd) {
        if (!cmdStr || !cmdStr[0]) return false;

        if (std::strncmp(cmdStr, "OBJ+:", 5) == 0) {
            if (!policy::WireSanitizer::IsValidWorldPos(cmd.x, cmd.y, cmd.z)) return true;
            unsigned oid = 0, model = 0, noOff = 0;
            int hDeg = 0;
            int n = std::sscanf(cmdStr + 5, "%u:%X:%u:%d", &oid, &model, &noOff, &hDeg);
            if (n >= 2 && oid != 0 && model != 0) {
                if (partnerObjects_.size() >= kMaxPartnerObjects && !partnerObjects_.count(oid)) {
                    auto oldest = partnerObjects_.begin();
                    if (oldest->second.streamingModel != 0) {
                        iv::MarkModelAsNoLongerNeeded(oldest->second.streamingModel);
                    }
                    if (oldest->second.handle != 0) {
                        iv::Object copy = oldest->second.handle;
                        iv::DeleteObject(&copy);
                    }
                    partnerObjects_.erase(oldest);
                }
                PartnerObjRecord& po = partnerObjects_[oid];
                po.model    = model;
                po.x = cmd.x; po.y = cmd.y; po.z = cmd.z;
                po.noOffset = (noOff != 0);
                po.failed   = false;
                if (n >= 4) po.heading = static_cast<float>(hDeg);
            }
            return true;
        }
        if (std::strncmp(cmdStr, "OBJM:", 5) == 0) {
            if (!policy::WireSanitizer::IsValidWorldPos(cmd.x, cmd.y, cmd.z)) return true;
            unsigned oid = 0;
            int hDeg = 0;
            int n = std::sscanf(cmdStr + 5, "%u:%d", &oid, &hDeg);
            if (n >= 1) {
                auto it = partnerObjects_.find(oid);
                if (it != partnerObjects_.end()) {
                    PartnerObjRecord& po = it->second;
                    po.x = cmd.x; po.y = cmd.y; po.z = cmd.z;
                    if (n >= 2) po.heading = static_cast<float>(hDeg);
                    if (iv::DoesObjectExist(po.handle)) {
                        iv::SetObjectCoordinates(po.handle, cmd.x, cmd.y, cmd.z);
                        if (n >= 2) iv::SetObjectHeading(po.handle, po.heading);
                    }
                }
            }
            return true;
        }
        if (std::strncmp(cmdStr, "OBJ-:", 5) == 0) {
            unsigned oid = 0;
            if (std::sscanf(cmdStr + 5, "%u", &oid) == 1) {
                auto it = partnerObjects_.find(oid);
                if (it != partnerObjects_.end()) {
                    DestroyPartnerObject(it->second);
                    partnerObjects_.erase(it);
                }
            }
            return true;
        }
        if (std::strncmp(cmdStr, "PKP+:", 5) == 0) {
            if (!policy::WireSanitizer::IsValidWorldPos(cmd.x, cmd.y, cmd.z)) return true;
            unsigned pid = 0, model = 0, ptype = 0;
            if (std::sscanf(cmdStr + 5, "%u:%X:%u", &pid, &model, &ptype) >= 2 &&
                pid != 0 && model != 0) {
                if (partnerPickups_.size() >= kMaxPartnerPickups && !partnerPickups_.count(pid)) {
                    auto oldest = partnerPickups_.begin();
                    DestroyPartnerPickup(oldest->second);
                    partnerPickups_.erase(oldest);
                }
                PartnerPickupRecord& pp = partnerPickups_[pid];
                pp.model = model;
                pp.type  = ptype;
                pp.x = cmd.x; pp.y = cmd.y; pp.z = cmd.z;
                pp.failed = false;
            }
            return true;
        }
        if (std::strncmp(cmdStr, "PKP-:", 5) == 0) {
            unsigned pid = 0;
            if (std::sscanf(cmdStr + 5, "%u", &pid) == 1) {
                auto it = partnerPickups_.find(pid);
                if (it != partnerPickups_.end()) {
                    DestroyPartnerPickup(it->second);
                    partnerPickups_.erase(it);
                }
            }
            return true;
        }
        return false;
    }

    // Non-blocking Partner streaming/spawn for objects then pickups.
    void TickPartner(uint32_t nowMs, float lx, float ly, float lz, bool partnerInCutscene) {
        if (partnerInCutscene) return;
        TickPartnerObjects(nowMs, lx, ly, lz);
        TickPartnerPickups(nowMs, lx, ly, lz);
    }

    void Reset() {
        for (auto& kv : partnerObjects_) DestroyPartnerObject(kv.second);
        partnerObjects_.clear();
        for (auto& kv : partnerPickups_) DestroyPartnerPickup(kv.second);
        partnerPickups_.clear();

        activeHostObjects_.clear();
        hostObjHandleToId_.clear();
        activeHostPickups_.clear();
        hostPickupHandleToId_.clear();

        nextHostObjId_    = 1;
        nextHostPickupId_ = 1;
        lastObjPollMs_    = 0;
        lastPickupPollMs_ = 0;
    }

private:
    struct HostObjRecord {
        iv::Object handle   = 0;
        uint32_t   model    = 0;
        float      x = 0.0f, y = 0.0f, z = 0.0f;
        bool       noOffset = false;
        float      heading  = 0.0f;
    };

    struct PartnerObjRecord {
        uint32_t   model          = 0;
        float      x = 0.0f, y = 0.0f, z = 0.0f;
        bool       noOffset       = false;
        float      heading        = 0.0f;
        iv::Object handle         = 0;
        uint32_t   streamingModel = 0;
        uint32_t   streamStartMs  = 0;
        bool       failed         = false;
    };

    struct HostPickupRecord {
        iv::Pickup handle = 0;
        uint32_t   model  = 0;
        uint32_t   type   = 0;
        float      x = 0.0f, y = 0.0f, z = 0.0f;
    };

    struct PartnerPickupRecord {
        uint32_t   model          = 0;
        uint32_t   type           = 0;
        float      x = 0.0f, y = 0.0f, z = 0.0f;
        iv::Pickup handle         = 0;
        uint32_t   streamingModel = 0;
        uint32_t   streamStartMs  = 0;
        bool       failed         = false;
    };

    static int HeadingDeg(float heading) {
        int d = static_cast<int>(std::round(heading)) % 360;
        if (d < 0) d += 360;
        return d;
    }

    static void DestroyPartnerObject(PartnerObjRecord& po) {
        if (po.streamingModel != 0) iv::MarkModelAsNoLongerNeeded(po.streamingModel);
        if (po.handle != 0) {
            iv::Object copy = po.handle;
            iv::DeleteObject(&copy);
        }
        po.streamingModel = 0;
        po.handle = 0;
    }

    static void DestroyPartnerPickup(PartnerPickupRecord& pp) {
        if (pp.streamingModel != 0) iv::MarkModelAsNoLongerNeeded(pp.streamingModel);
        if (pp.handle != 0 && iv::DoesPickupExist(pp.handle)) iv::RemovePickup(pp.handle);
        pp.streamingModel = 0;
        pp.handle = 0;
    }

    static void SendSysCmd(NetClient& net, uint32_t targetId, const char* body,
                           float x, float y, float z, uint8_t flag, uint32_t netId) {
        if (!net.IsConnected()) return;
        CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        cmd.targetPlayerId = targetId;
        cmd.x = x; cmd.y = y; cmd.z = z;
        cmd.flag = flag;
        cmd.netId = netId;
        std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:%s", body);
        net.SendReliable(MsgType::CoopCmd, cmd);
    }

    void TickPartnerObjects(uint32_t nowMs, float lx, float ly, float lz) {
        for (auto& kv : partnerObjects_) {
            PartnerObjRecord& po = kv.second;
            if (po.failed || iv::DoesObjectExist(po.handle)) continue;
            float dx = po.x - lx, dy = po.y - ly, dz = po.z - lz;
            if ((dx * dx + dy * dy + dz * dz) > (kPartnerSpawnDistM * kPartnerSpawnDistM)) {
                if (po.streamingModel != 0) {
                    iv::MarkModelAsNoLongerNeeded(po.streamingModel);
                    po.streamingModel = 0;
                }
                continue;
            }
            if (!iv::IsModelInCdimage(po.model)) { po.failed = true; continue; }
            if (po.streamingModel == 0) {
                po.streamingModel = po.model;
                po.streamStartMs  = nowMs;
                iv::RequestModel(po.model);
            }
            if (!iv::HasModelLoaded(po.model)) {
                if (nowMs - po.streamStartMs >= kModelStreamTimeoutMs) {
                    iv::MarkModelAsNoLongerNeeded(po.streamingModel);
                    po.streamingModel = 0;
                    po.failed = true;
                }
                continue;
            }
            iv::Object h = 0;
            if (po.noOffset) iv::CreateObjectNoOffset(po.model, po.x, po.y, po.z, &h, true);
            else             iv::CreateObject(po.model, po.x, po.y, po.z, &h, true);
            iv::MarkModelAsNoLongerNeeded(po.streamingModel);
            po.streamingModel = 0;
            if (iv::DoesObjectExist(h)) {
                po.handle = h;
                iv::SetObjectHeading(h, po.heading);
            } else {
                po.failed = true;
            }
        }
    }

    void TickPartnerPickups(uint32_t nowMs, float lx, float ly, float lz) {
        for (auto& kv : partnerPickups_) {
            PartnerPickupRecord& pp = kv.second;
            if (pp.handle != 0) {
                if (!iv::DoesPickupExist(pp.handle) || iv::HasPickupBeenCollected(pp.handle)) {
                    pp.handle = 0;
                    pp.failed = true;
                }
                continue;
            }
            if (pp.failed) continue;
            float dx = pp.x - lx, dy = pp.y - ly, dz = pp.z - lz;
            if ((dx * dx + dy * dy + dz * dz) > (kPartnerSpawnDistM * kPartnerSpawnDistM)) {
                if (pp.streamingModel != 0) {
                    iv::MarkModelAsNoLongerNeeded(pp.streamingModel);
                    pp.streamingModel = 0;
                }
                continue;
            }
            if (!iv::IsModelInCdimage(pp.model)) { pp.failed = true; continue; }
            if (pp.streamingModel == 0) {
                pp.streamingModel = pp.model;
                pp.streamStartMs  = nowMs;
                iv::RequestModel(pp.model);
            }
            if (!iv::HasModelLoaded(pp.model)) {
                if (nowMs - pp.streamStartMs >= kModelStreamTimeoutMs) {
                    iv::MarkModelAsNoLongerNeeded(pp.streamingModel);
                    pp.streamingModel = 0;
                    pp.failed = true;
                }
                continue;
            }
            iv::Pickup h = 0;
            iv::CreatePickup(pp.model, pp.type, pp.x, pp.y, pp.z, &h);
            iv::MarkModelAsNoLongerNeeded(pp.streamingModel);
            pp.streamingModel = 0;
            if (h != 0) {
                pp.handle = h;
            } else {
                pp.failed = true;
            }
        }
    }

    std::map<uint32_t, HostObjRecord>   activeHostObjects_;
    std::map<iv::Object, uint32_t>      hostObjHandleToId_;
    std::map<uint32_t, PartnerObjRecord> partnerObjects_;
    std::map<uint32_t, HostPickupRecord> activeHostPickups_;
    std::map<iv::Pickup, uint32_t>      hostPickupHandleToId_;
    std::map<uint32_t, PartnerPickupRecord> partnerPickups_;

    uint32_t nextHostObjId_    = 1;
    uint32_t nextHostPickupId_ = 1;
    uint32_t lastObjPollMs_    = 0;
    uint32_t lastPickupPollMs_ = 0;
};

} // namespace gciv
