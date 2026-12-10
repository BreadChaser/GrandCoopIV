#pragma once

// Modular client-side co-op sync helpers: interpolated pose structs for the
// shared policy::SnapshotRing, explosion probe/relay with dedupe, shared
// vehicle radio sync, and clear-wanted broadcast/receive.
// Kept out of world_sync.hpp so both stay reviewable.

#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace gciv {
namespace ext {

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
// Explosion probe + relay. The local player's grenades/rockets are detected
// near their feet and rebroadcast; remote explosions pass through the dedupe
// guard so a relayed blast can never echo-loop.
// ---------------------------------------------------------------------------
class ExplosionSyncHelper {
public:
    void Reset() {
        guard_.Clear();
        lastProbeMs_ = 0;
    }

    void TickLocalExplosionProbe(uint32_t nowMs, iv::Ped localPed,
                                 uint32_t localPlayerId, NetClient& net) {
        if (!net.IsConnected()) return;
        if (!iv::DoesCharExist(localPed)) return;

        // Probe faster while the local player is firing/explosive-heavy,
        // otherwise on a steady 200ms cadence.
        const uint32_t interval = iv::IsCharShooting(localPed) ? 60u : 200u;
        if (lastProbeMs_ != 0 && nowMs - lastProbeMs_ < interval) return;
        lastProbeMs_ = nowMs;

        float px = 0, py = 0, pz = 0;
        iv::GetCharCoordinates(localPed, &px, &py, &pz);

        // Cover grenades (0), molotov (1), RPG (2), barrels/gas (3), cars (4), heli (5), petrol (6), bike (7), pipe/sticky (8)
        static constexpr int32_t kExplosiveTypes[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8 };
        for (int32_t type : kExplosiveTypes) {
            if (!iv::IsExplosionInSphere(type, px, py, pz, 35.0f)) continue;
            float ex = px, ey = py, ez = pz;
            LocateExplosionInSphere(type, px, py, pz, 35.0f, ex, ey, ez);
            if (guard_.IsDuplicate(ex, ey, ez, nowMs, 5.5f, 2600u)) break;
            guard_.Record(ex, ey, ez, nowMs);

            CoopCmdPayload cmd{};
            cmd.kind  = static_cast<uint8_t>(CoopCmdKind::ExplosionSync);
            cmd.flag  = static_cast<uint8_t>(type);
            cmd.netId = localPlayerId; // source player
            cmd.x     = ex;
            cmd.y     = ey;
            cmd.z     = ez;
            net.SendReliable(MsgType::CoopCmd, cmd);
            break;
        }
    }

    void SuppressAt(float x, float y, float z, uint32_t nowMs) {
        guard_.Record(x, y, z, nowMs);
    }

    void ApplyRemoteExplosion(uint32_t senderId, float x, float y, float z,
                              uint8_t explosionType, uint32_t nowMs) {
        (void)senderId;
        if (guard_.IsDuplicate(x, y, z, nowMs, 5.5f, 2600u)) return;
        guard_.Record(x, y, z, nowMs);
        iv::AddExplosion(x, y, z, static_cast<int32_t>(explosionType), 1.0f,
                         true, false, 1.0f);
    }

private:
    // Octree-refine IsExplosionInSphere from 35m down to ~3m so remote blasts
    // spawn where the grenade/rocket landed rather than at the shooter's feet.
    static void LocateExplosionInSphere(int32_t type, float px, float py, float pz,
                                        float radius, float& outX, float& outY, float& outZ) {
        float cx = px, cy = py, cz = pz;
        float r = radius;
        for (int step = 0; step < 4; ++step) {
            float half = r * 0.5f;
            float subR = r * 0.62f;
            bool found = false;
            if (iv::IsExplosionInSphere(type, cx, cy, cz, subR)) {
                r = subR;
                found = true;
            } else {
                for (int dx = -1; dx <= 1 && !found; dx += 2) {
                    for (int dy = -1; dy <= 1 && !found; dy += 2) {
                        for (int dz = -1; dz <= 1 && !found; dz += 2) {
                            float tx = cx + static_cast<float>(dx) * half;
                            float ty = cy + static_cast<float>(dy) * half;
                            float tz = cz + static_cast<float>(dz) * half;
                            if (iv::IsExplosionInSphere(type, tx, ty, tz, subR)) {
                                cx = tx; cy = ty; cz = tz;
                                r = subR;
                                found = true;
                            }
                        }
                    }
                }
            }
            if (!found) break;
        }
        outX = cx; outY = cy; outZ = cz;
    }

    policy::ExplosionDedupeGuard guard_;
    uint32_t lastProbeMs_ = 0;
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