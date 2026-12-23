#pragma once

#include "vehicle_controls.hpp"
#include "vehicle_sync_state.hpp"
#include "world_env_helpers.hpp"

namespace gciv {

inline void SetPoseControls(ext::VehiclePose& pose, const SyncedVehicleData& data) {
    pose.steer = pose.pedals = data.steerAngle;
    pose.hasPedals = policy::VehicleDamageMask::HasPedals(data.seatCount);
    pose.lampsLit = (data.flags & VF_BRAKELIGHTS) != 0;
    pose.handbrake = (data.flags & VF_HANDBRAKE) != 0;
}

// Called only after local driver, seat transition and stale ownership checks.
inline void PlayVehicleMotion(SyncedVehicleEntry& e, uint32_t nowMs, float dt, bool isHost,
                              float distToLocal, float cx, float cy, float cz) {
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
        SetPoseControls(target, e.data);
        target.qx = e.data.qx;
        target.qy = e.data.qy;
        target.qz = e.data.qz;
        target.qw = e.data.qw;
    }

    float speed = std::sqrt(target.velX * target.velX + target.velY * target.velY + target.velZ * target.velZ);
    float horizSpeed = std::sqrt(target.velX * target.velX + target.velY * target.velY);

    float dist = Math::Dist3D(cx, cy, cz, target.posX, target.posY, target.posZ);

    float cqx = 0, cqy = 0, cqz = 0, cqw = 1.0f;
    iv::GetVehicleQuaternion(e.handle, &cqx, &cqy, &cqz, &cqw);
    float tqx = target.qx, tqy = target.qy, tqz = target.qz, tqw = target.qw;
    Math::QuatNormalize(tqx, tqy, tqz, tqw);

#ifdef GCIV_PLAYTEST
    static uint32_t traceMs = 0;
    iv::Ped driver = 0;
    uint32_t driverModel = 0;
    iv::GetDriverOfCar(e.handle, &driver);
    if (iv::DoesCharExist(driver)) iv::GetCharModel(driver, &driverModel);
    const bool playerDriven = isHost ? e.data.ownerPlayerId != 0 : driverModel == iv::Models::PLAYER_NIKO;
    if (playerDriven && (speed > 0.5f || dist > 0.5f) && nowMs - traceMs >= 100u) {
        traceMs = nowMs;
        float copySpeed = 0;
        const auto lean = [](float x, float y, float z, float w) { // degrees to the side, from the right-hand vector
            return std::asin(Math::Clamp(2.0f * (x * z - w * y), -1.0f, 1.0f)) * 57.29578f;
        };
        iv::GetCarSpeed(e.handle, &copySpeed);
        const float dot = std::fabs(cqx * tqx + cqy * tqy + cqz * tqz + cqw * tqw);
        GCIV_LOG("CarMotion: net=%u real=%.1f copy=%.1f off=%.2f late=%.2f dz=%.2f turn=%.1f slide=%d wheels=%d lean=%.0f wantlean=%.0f",
                 e.data.netId, speed, copySpeed, dist, std::hypot(cx - e.data.posX, cy - e.data.posY), cz - target.posZ,
                 2.0f * std::acos(Math::Clamp(dot, 0.0f, 1.0f)) * 57.29578f, e.correctingSlide ? 1 : 0,
                 iv::IsVehicleOnAllWheels(e.handle) ? 1 : 0, lean(cqx, cqy, cqz, cqw), lean(tqx, tqy, tqz, tqw));
    }
#endif

    if (isHost && e.loadCollisionPinned && distToLocal > 65.0f) {
        iv::SetLoadCollisionForCarFlag(e.handle, false);
        e.loadCollisionPinned = false;
    }

    auto controls = policy::VehicleControls::Guess(target.lampsLit, speed);
    if (target.hasPedals) {
        controls.UnpackPedals(target.pedals);
        controls.handbrake = target.handbrake;
    }
    controls.steer = target.steer;
    if (!VehicleControls::Show(e.handle, controls)) {
        iv::SetVehicleSteerBias(e.handle, Math::Clamp(target.steer, -0.55f, 0.55f));
    }

    const VehicleControls::KeepSpinning wheels(e.handle);
    const bool onWheels = VehicleControls::HasWheels(e.handle) && iv::IsVehicleOnAllWheels(e.handle);
    const bool wasCorrecting = e.correctingSlide;
    e.correctingSlide = false;
    if (policy::ShouldTeleportSnap(cx - target.posX, cy - target.posY,
                                   cz - target.posZ, e.poses.teleportSnapDist)) {
        if (!isHost && dist > 40.0f) {
            iv::RequestCollisionAtPosn(target.posX, target.posY, target.posZ);
        }
        iv::SetCarCoordinatesNoOffset(e.handle, target.posX, target.posY, target.posZ);
        iv::SetVehicleQuaternion(e.handle, tqx, tqy, tqz, tqw);
        iv::SetCarForwardSpeed(e.handle, (speed >= 0.35f) ?
            policy::VehicleAuthority::ForwardSpeed(tqx, tqy, tqz, tqw, target.velX, target.velY) : 0.0f);
    } else if (speed < 0.35f) {
        float a = 1.0f - std::exp(-10.0f * dt);
        if (dist > 0.15f || policy::VehicleWheelDrivePolicy::NeedsFloatFix(cz, target.posZ, onWheels)) {
            const float xy = policy::VehicleMotion::PositionBlend(
                std::hypot(target.posX - cx, target.posY - cy), dt, 10.f);
            iv::SetCarCoordinatesNoOffset(e.handle,
                                          Math::Lerp(cx, target.posX, xy),
                                          Math::Lerp(cy, target.posY, xy),
                                          policy::VehicleWheelDrivePolicy::ReplicaZ(cz, target.posZ, onWheels, dt));
            if (policy::VehicleWheelDrivePolicy::NeedsGroundSnap(cz, target.posZ)) {
                iv::SetCarOnGroundProperly(e.handle);
            }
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
        const bool bike = iv::IsThisModelABike(e.data.modelHash);
        // The copy's own physics holds a bike upright, at its upright height, and brakes one that is tilted
        // against that: while it leans it is put on the driver's smoothed path itself.
        const bool leaning = bike && policy::VehicleMotion::Leans(tqx, tqy, tqz, tqw);
        const float replicaZ = leaning ? target.posZ
            : policy::VehicleWheelDrivePolicy::ReplicaZ(cz, target.posZ, onWheels, dt);
        // Preserve wheel rotation when the car tracks the road in either gear.
        const float aRot = policy::VehicleMotion::RotationBlend(
            cqx * tqx + cqy * tqy + cqz * tqz + cqw * tqw, dt, bike);
        float nqx, nqy, nqz, nqw;
        Math::QuatSlerp(cqx, cqy, cqz, cqw, tqx, tqy, tqz, tqw, aRot, nqx, nqy, nqz, nqw);

        // Normalized horizontal forward unit vector of the car's current orientation.
        // GTA IV is right-handed Z-up with +Y forward: q * (0,1,0) * q^-1 has
        // fwdX = 2*(qx*qy - qw*qz), fwdY = 1 - 2*(qx*qx + qz*qz), reducing to
        // (-sin h, cos h) for pure CCW yaw h (0 = North/+Y, 90 = West/-X).
        float fwdX = 0.0f, fwdY = 0.0f;
        policy::VehicleWheelDrivePolicy::QuatForwardXY(cqx, cqy, cqz, cqw, fwdX, fwdY);
        float dx = target.posX - cx;
        float dy = target.posY - cy;
        float absDz = std::fabs(target.posZ - cz);
        float alongErr = 0.0f, latErr = 0.0f;
        policy::VehicleWheelDrivePolicy::ComputeForwardAndLateralError(
            fwdX, fwdY, dx, dy, alongErr, latErr);
        float fwdDotVel = fwdX * target.velX + fwdY * target.velY;

        if (!leaning && policy::VehicleWheelDrivePolicy::ShouldUseVelocityDrive(
                horizSpeed, fwdDotVel, dist, latErr, absDz, wasCorrecting)) {
            if (policy::VehicleWheelDrivePolicy::NeedsFloatFix(cz, target.posZ, onWheels)) {
                iv::SetCarCoordinatesNoOffset(e.handle, cx, cy, replicaZ);
            }
            iv::SetVehicleQuaternion(e.handle, nqx, nqy, nqz, nqw);
            iv::SetCarForwardSpeed(e.handle,
                policy::VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(fwdDotVel, alongErr));
        } else {
            e.correctingSlide = true;
            const float sideways = fwdX * target.velY - fwdY * target.velX;
            const float aPos = leaning ? 1.f : policy::VehicleMotion::PositionBlend(std::hypot(dx, dy), dt, 16.f, sideways);
            float nx = Math::Lerp(cx, target.posX, aPos);
            float ny = Math::Lerp(cy, target.posY, aPos);
            const bool groundSnap = policy::VehicleWheelDrivePolicy::NeedsGroundSnap(cz, target.posZ);
            iv::SetCarCoordinatesNoOffset(e.handle, nx, ny, replicaZ);
            if (groundSnap && !leaning) iv::SetCarOnGroundProperly(e.handle);
            iv::SetVehicleQuaternion(e.handle, nqx, nqy, nqz, nqw);
            iv::SetCarForwardSpeed(e.handle, policy::VehicleAuthority::ForwardSpeed(
                nqx, nqy, nqz, nqw, target.velX, target.velY));
        }
    }
}

} // namespace gciv
