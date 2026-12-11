#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "../shared/bowling_policy.hpp"
#include "../shared/sync_policies.hpp"

#include <array>
#include <map>

namespace gciv {

// Spectator props follow authoritative transforms and have no local physics.
// The partner's ambient bowling scripts may still run in the same interior.
class BowlingPropSync {
public:
    static bool IsBowlingModel(uint32_t model) {
        return model == Prop::Pin || model == Prop::Ball;
    }

    void OnCreate(uint32_t model, iv::Object handle) {
        if (handle == 0 || !IsBowlingModel(model)) return;
        for (auto& prop : local_) {
            if (prop.handle == handle) return;
            if (prop.handle != 0) continue;
            prop = {};
            prop.handle = handle;
            prop.model = model;
            prop.id = ++nextId_;
            return;
        }
    }

    // Forward the script's requested visibility when we stop mirroring.
    bool ScriptVisibility(iv::Object handle, bool visible) {
        for (auto& prop : local_) {
            if (prop.handle != handle || handle == 0) continue;
            prop.visible = visible;
            return visible && !prop.suppressed;
        }
        return visible;
    }

    void TickHost(uint32_t nowMs, NetClient& net, float x, float y, float z, bool active) {
        if (nowMs - polledMs_ < 80u) return;
        polledMs_ = nowMs;
        for (auto& prop : local_) {
            if (prop.handle == 0) continue;
            const bool exists = IsSameObject(prop);
            if (active && exists && PollOne(nowMs, prop, net, x, y, z)) continue;
            if (prop.sentMs != 0) {
                Send(net, prop, nullptr);
                prop.sentMs = 0;
            }
            if (!exists) prop = {};
        }
    }

    void Apply(const CoopCmdPayload& cmd, uint32_t sender, uint32_t seq, const NetClient& net,
               uint32_t nowMs) {
        if (net.IsHost() || sender == 0 || sender != net.GetHostPlayerId() ||
            policy::TimeDiffMs(seq, net.GetHostSinceSequence()) <= 0 || cmd.netId == 0) return;
        if (sender != fromHost_) {
            ResetRemote();
            fromHost_ = sender;
        }
        const uint8_t kind = cmd.flag & 0x7Fu;
        Pose pose;
        if (kind != 0) {
            if (kind > 2 || !policy::WireSanitizer::IsValidWorldPos(cmd.x, cmd.y, cmd.z)) return;
            char text[sizeof(cmd.text) + 1]{};
            std::memcpy(text, cmd.text, sizeof(cmd.text));
            if (!pose.Parse(text + 9)) return;
            pose.x = cmd.x;
            pose.y = cmd.y;
            pose.z = cmd.z;
            pose.visible = (cmd.flag & 0x80u) == 0;
        }
        if (remote_.size() >= 64 && !remote_.count(cmd.netId)) return;
        auto& prop = remote_[cmd.netId];
        if (!prop.order.Accept(seq)) return;
        if (kind == 0) {
            Release(prop);
        } else {
            prop.model = kind == 1 ? Prop::Pin : Prop::Ball;
            prop.pose = pose;
            prop.dirty = true;
        }
        prop.receivedMs = nowMs;
    }

    void TickPartner(uint32_t nowMs, float x, float y, float z) {
        if (nowMs - polledMs_ < 25u) return;
        polledMs_ = nowMs;
        bool mirroring = false;
        for (auto it = remote_.begin(); it != remote_.end();) {
            auto& prop = it->second;
            if (nowMs - prop.receivedMs >= Prop::ExpiryMs) {
                Release(prop);
                it = remote_.erase(it);
                continue;
            }
            if (prop.model != 0) {
                if (prop.pose.Near(x, y, z)) {
                    ApplyPose(prop);
                    mirroring = true;
                } else {
                    Despawn(prop);
                }
            }
            ++it;
        }
        for (auto& prop : local_) {
            if (prop.handle == 0) continue;
            if (!IsSameObject(prop)) {
                prop = {};
            } else if (prop.suppressed != mirroring) {
                iv::Call<void>(0x372C7B2Au, prop.handle, prop.visible && !mirroring);
                prop.suppressed = mirroring;
            }
        }
    }

    void ResetRemote() {
        for (auto& kv : remote_) Release(kv.second);
        remote_.clear();
        for (auto& prop : local_) {
            if (prop.suppressed && IsSameObject(prop)) {
                iv::Call<void>(0x372C7B2Au, prop.handle, prop.visible);
            }
            prop.suppressed = false;
            prop.sentMs = 0;
        }
        fromHost_ = 0;
    }

private:
    using Prop = policy::BowlingProp;
    using Pose = Prop::Pose;

    struct LocalProp {
        iv::Object handle = 0;
        uint32_t model = 0;
        uint32_t id = 0;
        bool visible = true;
        bool suppressed = false;
        uint32_t sentMs = 0;
        Pose lastPose;
    };

    struct RemoteProp {
        iv::Object handle = 0;
        uint32_t model = 0;
        bool streaming = false;
        bool dirty = false;
        Pose pose;
        policy::LatestSequence order;
        uint32_t receivedMs = 0;
    };

    static bool IsSameObject(const LocalProp& prop) {
        if (prop.handle == 0 || !iv::DoesObjectExist(prop.handle)) return false;
        uint32_t model = 0;
        iv::Call<void>(0x5CC55619u, prop.handle, &model);
        return model == prop.model;
    }

    static bool PollOne(uint32_t nowMs, LocalProp& prop, NetClient& net,
                        float x, float y, float z) {
        Pose pose;
        iv::GetObjectCoordinates(prop.handle, &pose.x, &pose.y, &pose.z);
        if (!pose.Near(x, y, z) || !policy::WireSanitizer::IsValidWorldPos(pose.x, pose.y, pose.z)) {
            return false;
        }
        auto& q = pose.rotation;
        iv::Call<void>(0x0F731898u, prop.handle, &q[0], &q[1], &q[2], &q[3]);
        if (!pose.NormalizeRotation()) return false;
        iv::Call<void>(0x561509ADu, prop.handle, &pose.room);
        pose.visible = prop.visible;
        if (prop.sentMs == 0 || nowMs - prop.sentMs >= 600u || pose.Changed(prop.lastPose)) {
            Send(net, prop, &pose);
            prop.lastPose = pose;
            prop.sentMs = nowMs;
        }
        return true;
    }

    static void Send(NetClient& net, const LocalProp& prop, const Pose* pose) {
        CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        cmd.netId = prop.id;
        if (!pose) {
            std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:BPO:");
        } else {
            cmd.flag = static_cast<uint8_t>(prop.model == Prop::Pin ? 1u : 2u);
            if (!pose->visible) cmd.flag |= 0x80u;
            cmd.x = pose->x;
            cmd.y = pose->y;
            cmd.z = pose->z;
            pose->Format(cmd.text, sizeof(cmd.text));
        }
        net.SendReliable(MsgType::CoopCmd, cmd);
    }

    static void Despawn(RemoteProp& prop) {
        if (prop.streaming) iv::MarkModelAsNoLongerNeeded(prop.model);
        if (iv::DoesObjectExist(prop.handle)) iv::DeleteObject(&prop.handle);
        prop.handle = 0;
        prop.streaming = false;
    }

    static void Release(RemoteProp& prop) {
        Despawn(prop);
        prop.model = 0;
    }

    static void ApplyPose(RemoteProp& prop) {
        const auto& pose = prop.pose;
        if (!iv::DoesObjectExist(prop.handle)) {
            if (!prop.streaming) {
                iv::RequestModel(prop.model);
                prop.streaming = true;
            }
            if (!iv::HasModelLoaded(prop.model)) return;
            iv::CreateObjectNoOffset(prop.model, pose.x, pose.y, pose.z, &prop.handle);
            iv::MarkModelAsNoLongerNeeded(prop.model);
            prop.streaming = false;
            if (!iv::DoesObjectExist(prop.handle)) return;
            iv::Call<void>(0x7CA8382Bu, prop.handle, true);
            iv::Call<void>(0x24A40229u, prop.handle, false);
            prop.dirty = true;
        }
        if (!prop.dirty) return;
        const auto& q = pose.rotation;
        iv::SetObjectCoordinates(prop.handle, pose.x, pose.y, pose.z);
        iv::Call<void>(0x71270D73u, prop.handle, q[0], q[1], q[2], q[3]);
        if (pose.room != 0) iv::Call<void>(0x67D83807u, prop.handle, pose.room);
        iv::Call<void>(0x372C7B2Au, prop.handle, pose.visible);
        prop.dirty = false;
    }

    std::array<LocalProp, 64> local_{};
    std::map<uint32_t, RemoteProp> remote_;
    uint32_t nextId_ = 0;
    uint32_t polledMs_ = 0;
    uint32_t fromHost_ = 0;
};

} // namespace gciv
