#pragma once

// Modular client-side co-op sync helpers: interpolated pose structs for the
// shared policy::SnapshotRing, explosion probe/relay with dedupe, shared
// vehicle radio sync, and clear-wanted broadcast/receive.
// Kept out of world_sync.hpp so both stay reviewable.

#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "player_damage_filter.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace gciv {
namespace ext {

inline void ComputeAimTarget(iv::Ped ped, float& outX, float& outY, float& outZ) {
    iv::Camera cam = 0;
    iv::GetGameCam(&cam);
    if (cam != 0) {
        float cx = 0, cy = 0, cz = 0;
        float rx = 0, ry = 0, rz = 0;
        iv::GetCamPos(cam, &cx, &cy, &cz);
        iv::GetCamRot(cam, &rx, &ry, &rz);
        if (policy::WireSanitizer::IsValidWorldPos(cx, cy, cz) &&
            (std::fabs(cx) > 0.1f || std::fabs(cy) > 0.1f)) {
            constexpr float kD2R = 0.017453292519943295f;
            const float pitch = rx * kD2R, yaw = rz * kD2R;
            const float cp = std::cos(pitch);
            outX = cx - std::sin(yaw) * cp * 60.0f;
            outY = cy + std::cos(yaw) * cp * 60.0f;
            outZ = cz + std::sin(pitch) * 60.0f;
            return;
        }
    }
    iv::GetOffsetFromCharInWorldCoords(ped, 0.0f, 40.0f, 0.5f, &outX, &outY, &outZ);
}

inline void CaptureMeleeTarget(iv::Ped localPed, PlayerStatePayload& state) {
    const auto player = iv::GetPlayerId();
    if (!iv::IsPlayerTargettingAnything(player)) return;
    std::vector<iv::Ped> peds;
    iv::GetAllPedHandles(peds);
    for (const iv::Ped ped : peds) {
        if (ped == localPed || !iv::IsPlayerTargettingChar(player, ped)) continue;
        iv::GetCharCoordinates(ped, &state.aimX, &state.aimY, &state.aimZ);
        state.flags |= PF_MELEE_TARGET;
        return;
    }
}

// ---------------------------------------------------------------------------
// Small self-contained math (mirrors gciv::Math from world_sync.hpp so this
// header has no include-cycle dependency on it)
// ---------------------------------------------------------------------------
inline float Lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

inline float LerpAngleDeg(float a, float b, float t) {
    float diff = std::fmod(b - a + 540.0f, 360.0f) - 180.0f;
    return std::fmod(a + diff * t + 360.0f, 360.0f);
}

inline void QuatNormalize(float& x, float& y, float& z, float& w) {
    if (!policy::WireSanitizer::SanitizeQuat(x, y, z, w)) {
        x = 0.0f; y = 0.0f; z = 0.0f; w = 1.0f;
    }
}

inline void QuatSlerp(float ax, float ay, float az, float aw,
                      float bx, float by, float bz, float bw,
                      float t,
                      float& ox, float& oy, float& oz, float& ow) {
    // Guard non-finite / degenerate inputs before any trig: a NaN quaternion
    // would otherwise poison the native SetVehicleQuaternion call downstream.
    if (!policy::WireSanitizer::SanitizeQuat(ax, ay, az, aw)) {
        ox = 0.0f; oy = 0.0f; oz = 0.0f; ow = 1.0f;
        return;
    }
    if (!policy::WireSanitizer::SanitizeQuat(bx, by, bz, bw)) {
        ox = 0.0f; oy = 0.0f; oz = 0.0f; ow = 1.0f;
        return;
    }
    if (!policy::WireSanitizer::IsFinite(t)) t = 0.0f;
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
    if (dot > 1.0f) dot = 1.0f;
    if (dot < -1.0f) dot = -1.0f;
    float theta0 = std::acos(dot);
    float theta  = theta0 * t;
    float sinT   = std::sin(theta);
    float sinT0  = std::sin(theta0);
    if (std::fabs(sinT0) < 1e-6f) {
        ox = Lerp(ax, bx, t);
        oy = Lerp(ay, by, t);
        oz = Lerp(az, bz, t);
        ow = Lerp(aw, bw, t);
        QuatNormalize(ox, oy, oz, ow);
        return;
    }
    float s0 = std::cos(theta) - dot * sinT / sinT0;
    float s1 = sinT / sinT0;
    ox = s0 * ax + s1 * bx;
    oy = s0 * ay + s1 * by;
    oz = s0 * az + s1 * bz;
    ow = s0 * aw + s1 * bw;
    QuatNormalize(ox, oy, oz, ow);
}

// ---------------------------------------------------------------------------
// Clean pose structs stored inside policy::SnapshotRing
// ---------------------------------------------------------------------------
struct RemotePlayerPose {
    float posX = 0, posY = 0, posZ = 0;
    float velX = 0, velY = 0, velZ = 0;
    float heading = 0;
};

struct VehiclePose {
    float posX = 0, posY = 0, posZ = 0;
    float velX = 0, velY = 0, velZ = 0;
    float qx = 0, qy = 0, qz = 0, qw = 1;
};

struct PedPose {
    float posX = 0, posY = 0, posZ = 0;
    float velX = 0, velY = 0, velZ = 0;
    float heading = 0;
};

using PlayerPoseRing  = policy::SnapshotRing<RemotePlayerPose>;
using VehiclePoseRing = policy::SnapshotRing<VehiclePose>;
using PedPoseRing     = policy::SnapshotRing<PedPose>;

// ---------------------------------------------------------------------------
// Pose blending: linear position between the bracketing samples, shortest-arc
// heading / quaternion slerp, then bounded extrapolation along the newer
// sample's velocity (only when the ring ran past its newest sample).
// ---------------------------------------------------------------------------
inline void ApplyBoundedExtrapolation(float& x, float& y, float& z,
                                      float velX, float velY, float velZ,
                                      float extrapSec) {
    if (extrapSec <= 0.0f) return;
    x += velX * extrapSec;
    y += velY * extrapSec;
    z += velZ * extrapSec;
}

inline void BlendPlayerPose(const RemotePlayerPose& a, const RemotePlayerPose& b,
                            float alpha, float extrapSec, RemotePlayerPose& out) {
    out.posX    = Lerp(a.posX, b.posX, alpha);
    out.posY    = Lerp(a.posY, b.posY, alpha);
    out.posZ    = Lerp(a.posZ, b.posZ, alpha);
    out.heading = LerpAngleDeg(a.heading, b.heading, alpha);
    out.velX    = b.velX;
    out.velY    = b.velY;
    out.velZ    = b.velZ;
    ApplyBoundedExtrapolation(out.posX, out.posY, out.posZ,
                              b.velX, b.velY, b.velZ, extrapSec);
}

inline void BlendVehiclePose(const VehiclePose& a, const VehiclePose& b,
                             float alpha, float extrapSec, VehiclePose& out) {
    out.posX = Lerp(a.posX, b.posX, alpha);
    out.posY = Lerp(a.posY, b.posY, alpha);
    out.posZ = Lerp(a.posZ, b.posZ, alpha);
    QuatSlerp(a.qx, a.qy, a.qz, a.qw, b.qx, b.qy, b.qz, b.qw, alpha,
              out.qx, out.qy, out.qz, out.qw);
    QuatNormalize(out.qx, out.qy, out.qz, out.qw);
    out.velX = b.velX;
    out.velY = b.velY;
    out.velZ = b.velZ;
    ApplyBoundedExtrapolation(out.posX, out.posY, out.posZ,
                              b.velX, b.velY, b.velZ, extrapSec);
}

inline void BlendPedPose(const PedPose& a, const PedPose& b,
                         float alpha, float extrapSec, PedPose& out) {
    out.posX    = Lerp(a.posX, b.posX, alpha);
    out.posY    = Lerp(a.posY, b.posY, alpha);
    out.posZ    = Lerp(a.posZ, b.posZ, alpha);
    out.heading = LerpAngleDeg(a.heading, b.heading, alpha);
    out.velX    = b.velX;
    out.velY    = b.velY;
    out.velZ    = b.velZ;
    ApplyBoundedExtrapolation(out.posX, out.posY, out.posZ,
                              b.velX, b.velY, b.velZ, extrapSec);
}

// ---------------------------------------------------------------------------
// Relay new native explosions at their actual origin. Replaying a remote
// explosion bypasses capture, even when the local camera is at the blast.
// ---------------------------------------------------------------------------
class ExplosionSyncHelper {
public:
    void Reset() {
        guard_.Clear();
    }

    void TickLocalExplosions(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
        float px = 0, py = 0, pz = 0;
        iv::GetCharCoordinates(localPed, &px, &py, &pz);
        PlayerDamageFilter::Instance().DrainBlasts([&](const PlayerDamageFilter::Blast& blast) {
            if (nowMs - blast.stamp > 1000u || !policy::WireSanitizer::IsValidWorldPos(blast.x, blast.y, blast.z) ||
                std::hypot(std::hypot(blast.x - px, blast.y - py), blast.z - pz) > 35.0f ||
                guard_.IsDuplicate(blast.x, blast.y, blast.z, nowMs, 5.5f, 2600u)) return;
            guard_.Record(blast.x, blast.y, blast.z, nowMs);

            CoopCmdPayload cmd{};
            cmd.kind  = static_cast<uint8_t>(CoopCmdKind::ExplosionSync);
            cmd.flag  = blast.type;
            cmd.netId = net.GetLocalPlayerId();
            cmd.x     = blast.x;
            cmd.y     = blast.y;
            cmd.z     = blast.z;
            net.SendReliable(MsgType::CoopCmd, cmd);
#if defined(GCIV_DEV_TELEMETRY)
            GCIV_LOG("Explosion sync: outgoing type=%u pos=(%.1f,%.1f,%.1f)",
                     blast.type, blast.x, blast.y, blast.z);
#endif
        });
    }

    void SuppressAt(float x, float y, float z, uint32_t nowMs) {
        guard_.Record(x, y, z, nowMs);
    }

    void ApplyRemoteExplosion(iv::Ped source, float x, float y, float z,
                              uint8_t explosionType, uint32_t nowMs) {
        if (explosionType > 8 || guard_.IsDuplicate(x, y, z, nowMs, 5.5f, 2600u)) return;
        guard_.Record(x, y, z, nowMs);
        const auto* owner = IVHooks::Instance().PedAddress(source);
        const auto& filter = PlayerDamageFilter::Instance();
        if (filter.ReplayExplosion(owner, x, y, z, explosionType)) {
#if defined(GCIV_DEV_TELEMETRY)
            GCIV_LOG("Explosion sync: relayed type=%u pos=(%.1f,%.1f,%.1f) owner=%d", explosionType, x, y, z, source);
#endif
            return;
        }
        if (filter.Available()) {
            float px = 0, py = 0, pz = 0;
            iv::GetCharCoordinates(iv::GetLocalPlayerPed(), &px, &py, &pz);
            if (std::hypot(std::hypot(x - px, y - py), z - pz) < 35.0f) return;
        }
        iv::AddExplosion(x, y, z, static_cast<int32_t>(explosionType), 1.0f,
                         true, false, 1.0f);
    }

private:
    policy::ExplosionDedupeGuard guard_;
};

// ---------------------------------------------------------------------------
// Shared vehicle radio sync: the driver's station is authoritative and is
// broadcast to everyone in/near the car; passengers may retune locally, which
// opens a grace window before any remote station applies over their choice.
// ---------------------------------------------------------------------------
class RadioSyncHelper {
public:
    using NetIdResolver = std::function<uint32_t(iv::Vehicle)>;

    void Reset() {
        guard_.Clear();
        lastPollMs_          = 0;
        lastBroadcastMs_     = 0;
        lastDriverVehNetId_  = 0;
        lastLocalStation_    = 255;
        haveStation_         = false;
    }

    void TickSharedRadioSync(uint32_t nowMs, iv::Ped localPed, NetClient& net,
                             const NetIdResolver& resolveNetId) {
        if (!net.IsConnected()) return;
        if (!iv::DoesCharExist(localPed)) return;
        if (lastPollMs_ != 0 && nowMs - lastPollMs_ < 200) return;
        lastPollMs_ = nowMs;

        const uint8_t station = static_cast<uint8_t>(iv::GetPlayerRadioStationIndex());
        if (!policy::RadioSyncGuard::IsValidStationIndex(station)) return;

        bool     isDriver = false;
        iv::Vehicle veh   = 0;
        uint32_t vehNetId = 0;
        if (iv::IsCharInAnyCar(localPed)) {
            iv::StoreCarCharIsInNoSave(localPed, &veh);
            if (iv::DoesVehicleExist(veh)) {
                iv::Ped drv = 0;
                iv::GetDriverOfCar(veh, &drv);
                isDriver = (drv == localPed);
                if (isDriver && resolveNetId) vehNetId = resolveNetId(veh);
            }
        }

        if (!haveStation_) {
            haveStation_      = true;
            lastLocalStation_ = station;
            if (isDriver && vehNetId != 0) {
                lastDriverVehNetId_ = vehNetId;
                lastBroadcastMs_    = nowMs;
                CoopCmdPayload cmd{};
                cmd.kind  = static_cast<uint8_t>(CoopCmdKind::RadioSync);
                cmd.flag  = station;
                cmd.netId = vehNetId;
                net.SendReliable(MsgType::CoopCmd, cmd);
            }
            return;
        }

        bool stationChanged = (station != lastLocalStation_);
        if (stationChanged) {
            lastLocalStation_ = station;
            guard_.NoteLocalTune(station, nowMs);
        }

        // Broadcast when driver changes station, enters a new vehicle, or every 5s so
        // late-boarding passengers immediately sync to the driver's active station!
        bool vehChanged = (isDriver && vehNetId != 0 && vehNetId != lastDriverVehNetId_);
        bool periodic   = (isDriver && vehNetId != 0 && (nowMs - lastBroadcastMs_) >= 5000u);
        if (isDriver && vehNetId != 0 && (stationChanged || vehChanged || periodic)) {
            lastDriverVehNetId_ = vehNetId;
            lastBroadcastMs_    = nowMs;
            CoopCmdPayload cmd{};
            cmd.kind  = static_cast<uint8_t>(CoopCmdKind::RadioSync);
            cmd.flag  = station;
            cmd.netId = vehNetId;
            net.SendReliable(MsgType::CoopCmd, cmd);
        } else if (!isDriver) {
            lastDriverVehNetId_ = 0;
        }
    }

    void OnRemoteStation(uint32_t remoteVehNetId, uint8_t remoteStation,
                         const NetIdResolver& resolveNetId, uint32_t nowMs) {
        if (!policy::RadioSyncGuard::IsValidStationIndex(remoteStation)) return;

        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || !iv::IsCharInAnyCar(me)) return;

        iv::Vehicle veh = 0;
        iv::StoreCarCharIsInNoSave(me, &veh);
        if (!iv::DoesVehicleExist(veh)) return;

        if (remoteVehNetId != 0 && resolveNetId) {
            uint32_t myVehNetId = resolveNetId(veh);
            if (myVehNetId != 0 && myVehNetId != remoteVehNetId) return;
        }

        iv::Ped drv = 0;
        iv::GetDriverOfCar(veh, &drv);
        const bool isDriver = (drv == me);

        const uint8_t localStation =
            static_cast<uint8_t>(iv::GetPlayerRadioStationIndex());

        if (!guard_.ShouldApplyRemoteStation(remoteStation, localStation, isDriver, nowMs)) {
            return;
        }
        iv::RetuneRadioToStationIndex(remoteStation);
        lastLocalStation_ = remoteStation;
        guard_.NoteRemoteApplied(remoteStation);
    }

private:
    policy::RadioSyncGuard guard_;
    uint32_t lastPollMs_         = 0;
    uint32_t lastBroadcastMs_    = 0;
    uint32_t lastDriverVehNetId_ = 0;
    uint8_t  lastLocalStation_   = 255;
    bool     haveStation_        = false;
};

// ---------------------------------------------------------------------------
// Clear-wanted broadcast / receive. Both arm the WantedSyncGuard so Host
// world-state star writes are suppressed briefly after the clear.
// ---------------------------------------------------------------------------
inline void BroadcastClearWanted(NetClient& net, uint32_t nowMs,
                                 policy::WantedSyncGuard& guard) {
    iv::ClearWantedLevel(iv::GetPlayerId());
    guard.MarkCleared(nowMs);
    if (!net.IsConnected()) return;

    CoopCmdPayload cmd{};
    cmd.kind           = static_cast<uint8_t>(CoopCmdKind::ClearWanted);
    cmd.targetPlayerId = 0; // broadcast
    net.SendReliable(MsgType::CoopCmd, cmd);
}

inline void OnClearWantedCmd(policy::WantedSyncGuard& guard, uint32_t nowMs) {
    iv::ClearWantedLevel(iv::GetPlayerId());
    guard.MarkCleared(nowMs);
}

} // namespace ext
} // namespace gciv
