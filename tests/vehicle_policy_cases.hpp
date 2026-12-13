#pragma once

#include "shared/mission_seat_policy.hpp"
#include "shared/mission_combat_objectives.hpp"
#include "shared/sync_policies.hpp"

namespace gciv::tests {

inline void TestMissionCombatObjectives(void (*Check)(bool, const char*)) {
    using Objectives = policy::MissionCombatObjectives;
    Check(Objectives::AcceptVehicleHit("roman7", true, true, true, 1000, 1500),
          "the Uncle Vlad chase can observe a recent hit by the partner");
    Check(Objectives::AcceptVehicleHit("vlad3", true, true, true, 1000, 1500),
          "the laundry van can observe a recent hit by the partner");
    Check(!Objectives::AcceptVehicleHit("roman6", true, true, true, 1000, 1500),
          "unrelated mission scripts keep their native attribution");
    Check(!Objectives::AcceptVehicleHit("roman7", false, true, true, 1000, 1500),
          "queries for NPC attacks keep their native attribution");
    Check(!Objectives::AcceptVehicleHit("roman7", true, true, false, 1000, 1500),
          "ambient vehicles cannot trigger the chase");
    Check(!Objectives::AcceptVehicleHit("roman7", true, false, true, 1000, 1500),
          "a deleted target cannot trigger the chase");
    Check(!Objectives::AcceptVehicleHit("roman7", true, true, true, 1000, 2501),
          "a stale hit cannot trigger a later objective");
    Check(Objectives::ShouldStreamPed(170.0f, 30.0f, true),
          "a pursuing partner can still see mission peds ahead of the host");
    Check(!Objectives::ShouldStreamPed(170.0f, 30.0f, false),
          "ambient peds stay bounded to the host's area");
    Check(!Objectives::ShouldStreamPed(170.0f, 96.0f, true),
          "distant mission peds remain bounded around both players");
}

inline void TestMissionSeatPolicy(void (*Check)(bool, const char*)) {
    using Seat = gciv::policy::MissionSeatPolicy;
    const uint16_t front = Seat::SeatBit(0);
    const uint16_t rearRight = Seat::SeatBit(2);
    Check(Seat::AlternatePassenger(3, front) == 2, "story passenger moves partner to the rear");
    Check(Seat::AlternatePassenger(3, front | rearRight) == 1, "the other rear seat may be used");
    Check(Seat::AlternatePassenger(1, front) == Seat::kNoSeat, "a full coupe or bike requires an exit");
    Check(Seat::AlternatePassenger(1, Seat::kDriverBit) == 0, "a bike passenger yields the driver to the host");
    Check(Seat::AlternatePassenger(0, Seat::kDriverBit) == Seat::kNoSeat, "a one-person vehicle requires an exit");
    Check(Seat::AlternatePassenger(4, front | rearRight | Seat::SeatBit(1)) == 3,
          "a boat uses its actual passenger capacity");
    Check(Seat::AlternatePassenger(4, 0x0Fu) == Seat::kNoSeat, "a full boat requires an exit");
    Check(Seat::SeatBit(-2) == 0 && Seat::SeatBit(8) == 0, "no seat or an invalid seat cannot claim the driver");
    Check(Seat::IsActive(0xFFFFFF00u, 0x100u), "a seat reservation survives tick wrap");
    Check(!Seat::IsActive(1000, 1000 + Seat::kClaimMs), "an unfulfilled reservation expires");
    Check(Seat::CanReserveForGroupMember(true, false, 2.0f, 0.0f),
          "a story follower at the door can board without an explicit script task");
    Check(!Seat::CanReserveForGroupMember(true, true, 2.0f, 0.0f),
          "a follower already in a vehicle does not displace the partner");
    Check(!Seat::CanReserveForGroupMember(true, false, 2.0f, 5.0f),
          "a nearby follower cannot eject the partner from a moving ride");
    Check(!Seat::CanReserveForGroupMember(false, false, 2.0f, 0.0f),
          "ambient group members cannot claim a story seat");
    Check(Seat::CanRequestWheel(0.f) && Seat::CanRequestWheel(1.f),
          "a stopped story car still gives the host the wheel");
    Check(!Seat::CanRequestWheel(1.01f) && !Seat::CanRequestWheel(12.f),
          "a moving pickup keeps the partner at the wheel");
    Check(!Seat::CanRequestWheel(-1.f), "missing speed cannot trigger a driver claim");
    Check(Seat::HostOwnsDriver(false, true, 0), "a partner cannot take steering from an original NPC driver");
    Check(Seat::HostOwnsDriver(false, false, Seat::kDriverBit), "a scripted driver has priority before getting in");
    Check(!Seat::HostOwnsDriver(false, false, front), "a passenger claim leaves steering with the partner");
}

inline void TestVehicleDamageMask(void (*Check)(bool, const char*)) {
    using gciv::policy::VehicleDamageMask;
    uint8_t packed = VehicleDamageMask::Pack(0x05u, 0x0Au);
    Check(VehicleDamageMask::TyreBits(packed) == 0x05u, "vehDmg.tyreBits");
    Check(VehicleDamageMask::DoorBits(packed) == 0x0Au, "vehDmg.doorBits");
    Check(VehicleDamageMask::IsTyreBurst(packed, 0), "vehDmg.tyre0");
    Check(!VehicleDamageMask::IsTyreBurst(packed, 1), "vehDmg.tyre1");
    Check(VehicleDamageMask::IsTyreBurst(packed, 2), "vehDmg.tyre2");
    Check(!VehicleDamageMask::IsTyreBurst(packed, 3), "vehDmg.tyre3");
    Check(!VehicleDamageMask::IsDoorBroken(packed, 0), "vehDmg.door0");
    Check(VehicleDamageMask::IsDoorBroken(packed, 1), "vehDmg.door1");
    Check(!VehicleDamageMask::IsDoorBroken(packed, 2), "vehDmg.door2");
    Check(VehicleDamageMask::IsDoorBroken(packed, 3), "vehDmg.door3");
    Check(!VehicleDamageMask::IsTyreBurst(packed, -1), "vehDmg.tyreNegOob");
    Check(!VehicleDamageMask::IsDoorBroken(packed, 4), "vehDmg.doorHighOob");
    Check(VehicleDamageMask::Pack(0xFFu, 0xFFu) == 0xFFu, "vehDmg.maskClamps");
}

inline void TestVehicleDoorOpenPolicy(void (*Check)(bool, const char*)) {
    using gciv::policy::VehicleDoorOpenPolicy;

    // Opening: newly set bits only.
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x00u, 0x01u) == 0x01u, "vehDoor.openFL");
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x00u, 0x0Fu) == 0x0Fu, "vehDoor.openAllFour");
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x01u, 0x03u) == 0x02u, "vehDoor.openSecondOnly");
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x03u, 0x01u) == 0x00u, "vehDoor.noOpenOnClose");

    // Closing: newly cleared bits only.
    Check(VehicleDoorOpenPolicy::DiffToShut(0x01u, 0x00u) == 0x01u, "vehDoor.shutFL");
    Check(VehicleDoorOpenPolicy::DiffToShut(0x0Fu, 0x00u) == 0x0Fu, "vehDoor.shutAllFour");
    Check(VehicleDoorOpenPolicy::DiffToShut(0x03u, 0x01u) == 0x02u, "vehDoor.shutSecondOnly");
    Check(VehicleDoorOpenPolicy::DiffToShut(0x00u, 0x01u) == 0x00u, "vehDoor.noShutOnOpen");

    // Hood (bit 4) and trunk (bit 5) are part of the 6-door mask.
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x00u, 0x10u) == 0x10u, "vehDoor.openHood");
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x00u, 0x20u) == 0x20u, "vehDoor.openTrunk");
    Check(VehicleDoorOpenPolicy::DiffToShut(0x30u, 0x00u) == 0x30u, "vehDoor.shutHoodTrunk");

    // High bits (6..7) must be masked out of both directions.
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x00u, 0xC0u) == 0x00u, "vehDoor.maskHighOpen");
    Check(VehicleDoorOpenPolicy::DiffToShut(0xC0u, 0x00u) == 0x00u, "vehDoor.maskHighShut");
    Check(VehicleDoorOpenPolicy::DiffToOpen(0xC0u, 0xFFu) == 0x3Fu, "vehDoor.maskOpenMixed");
    Check(VehicleDoorOpenPolicy::DiffToShut(0xFFu, 0xC0u) == 0x3Fu, "vehDoor.maskShutMixed");
}

inline void TestVehicleWindowPolicy(void (*Check)(bool, const char*)) {
    using gciv::policy::VehicleWindowPolicy;

    Check(VehicleWindowPolicy::kMaxWindowCount == 4, "vehWin.maxCount");
    Check(VehicleWindowPolicy::kAllWindowsMask == 0x0Fu, "vehWin.allMask");

    // Initial intact -> broken broadcasts every newly shattered window.
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x00u, 0x0Fu) == 0x0Fu, "vehWin.initialAllBroken");
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x00u, 0x01u) == 0x01u, "vehWin.initialFL");
    Check(VehicleWindowPolicy::ShouldBroadcast(0x00u, 0x02u), "vehWin.shouldBroadcastNew");

    // Repeated already-broken state must not re-broadcast.
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x0Fu, 0x0Fu) == 0x00u, "vehWin.repeatNoDiff");
    Check(!VehicleWindowPolicy::ShouldBroadcast(0x03u, 0x03u), "vehWin.repeatNoBroadcast");

    // Upper bits (4..7) are masked out of both masks.
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x00u, 0xF0u) == 0x00u, "vehWin.maskUpperCur");
    Check(VehicleWindowPolicy::DiffNewlySmashed(0xF0u, 0xFFu) == 0x0Fu, "vehWin.maskUpperMixed");
    Check(VehicleWindowPolicy::DiffNewlySmashed(0xF0u, 0xF0u) == 0x00u, "vehWin.maskUpperRepeat");

    // Repair reset: mask drops to zero, then a fresh smash broadcasts again.
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x0Fu, 0x00u) == 0x00u, "vehWin.repairNoDiff");
    Check(!VehicleWindowPolicy::ShouldBroadcast(0x0Fu, 0x00u), "vehWin.repairNoBroadcast");
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x00u, 0x0Fu) == 0x0Fu, "vehWin.resmashAfterRepair");
}

inline void TestVehicleWheelDrivePolicy(void (*Check)(bool, const char*), void (*CheckNear)(float, float, const char*, float)) {
    using gciv::policy::VehicleWheelDrivePolicy;

    // QuatForwardXY: pure CCW yaw around +Z (0 = North/+Y, 90 = West/-X, 180 = South/-Y)
    float qFwdX = 0.0f, qFwdY = 0.0f;
    VehicleWheelDrivePolicy::QuatForwardXY(0.0f, 0.0f, 0.0f, 1.0f, qFwdX, qFwdY);
    CheckNear(qFwdX, 0.0f, "wheel.yaw0FwdX", 0.001f);
    CheckNear(qFwdY, 1.0f, "wheel.yaw0FwdY", 0.001f);

    const float kInvSqrt2 = 0.70710678f; // sin(45 deg) = cos(45 deg) -> pure 90 deg CCW yaw
    VehicleWheelDrivePolicy::QuatForwardXY(0.0f, 0.0f, kInvSqrt2, kInvSqrt2, qFwdX, qFwdY);
    CheckNear(qFwdX, -1.0f, "wheel.yaw90FwdX", 0.001f);
    CheckNear(qFwdY,  0.0f, "wheel.yaw90FwdY", 0.001f);

    VehicleWheelDrivePolicy::QuatForwardXY(0.0f, 0.0f, 1.0f, 0.0f, qFwdX, qFwdY);
    CheckNear(qFwdX,  0.0f, "wheel.yaw180FwdX", 0.001f);
    CheckNear(qFwdY, -1.0f, "wheel.yaw180FwdY", 0.001f);

    // ComputeForwardAndLateralError: car facing +Y, target ahead -> all along
    float fwdX = 0.0f, fwdY = 1.0f;
    float alongErr = 0.0f, latErr = 0.0f;
    VehicleWheelDrivePolicy::ComputeForwardAndLateralError(fwdX, fwdY, 0.0f, 10.0f, alongErr, latErr);
    CheckNear(alongErr, 10.0f, "wheel.alignedAhead", 0.01f);
    CheckNear(latErr, 0.0f, "wheel.alignedNoLateral", 0.01f);

    // Car facing +Y, target to the right (+X) -> all lateral
    VehicleWheelDrivePolicy::ComputeForwardAndLateralError(fwdX, fwdY, 5.0f, 0.0f, alongErr, latErr);
    CheckNear(alongErr, 0.0f, "wheel.perpendicularNoAlong", 0.01f);
    CheckNear(latErr, -5.0f, "wheel.perpendicularAllLateral", 0.01f);

    // Zero-length guard: fwdX=fwdY=0 -> 0/0
    VehicleWheelDrivePolicy::ComputeForwardAndLateralError(0.0f, 0.0f, 1.0f, 1.0f, alongErr, latErr);
    CheckNear(alongErr, 0.0f, "wheel.zeroGuardAlong", 0.01f);
    CheckNear(latErr, 0.0f, "wheel.zeroGuardLat", 0.01f);

    // ShouldUseVelocityDrive: fast enough, moving forward, close, low lateral error, small dz
    Check(VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, 5.0f, 1.0f, 0.5f, 0.3f), "wheel.shouldDriveFastClose");
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(0.5f, 0.5f, 1.0f, 0.5f, 0.3f), "wheel.rejectSlow");
    Check(VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, -5.0f, 1.0f, 0.5f, 0.3f), "wheel.rollInReverse");
    for (float sign : {-1.f, 1.f}) {
        Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(9.6f, sign * 8.3f, 0.2f, 0.1f, 0.f),
              "a turn with 4.8 m/s of slide needs sideways correction");
        Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.f, sign * 5.f, 0.6f, 0.6f, 0.f),
              "a car drifting half a lane off its path needs correction");
        Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.f, sign * 5.f, 0.4f, 0.4f, 0.f, true),
              "finish lateral correction before resuming wheel drive");
        Check(VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.f, sign * 5.f, 0.2f, 0.2f, 0.f, true),
              "wheel motion resumes after the slide settles");
    }
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(10.f, -3.f, 1.f, 0.f, 0.f), "wheel.rejectReverseSlide");
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(10.f, 3.f, 1.f, 0.f, 0.f), "wheel.rejectForwardSlide");
    CheckNear(VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(-5.f, -1.f), -8.f, "wheel.reverseBehind", 0.01f);
    CheckNear(VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(-5.f, 1.f), -2.f, "wheel.reverseAhead", 0.01f);
    CheckNear(VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(-5.f, 2.f), -0.2f, "wheel.neverFlipGear", 0.01f);
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, 0.3f, 1.0f, 0.5f, 0.3f), "wheel.rejectSidewaysDrift");
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, 5.0f, 5.0f, 0.5f, 0.3f), "wheel.rejectFar");
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, 5.0f, 1.0f, 2.0f, 0.3f), "wheel.rejectLateral");
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, 5.0f, 1.0f, 0.5f, 1.0f), "wheel.rejectDz");

    // ComputeCorrectedForwardSpeed: clamp to [0, 55], floor at 0.2 when fwdSpeed >= 0.8
    CheckNear(VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(5.0f, 0.0f), 5.0f, "wheel.speedNeutral", 0.01f);
    CheckNear(VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(5.0f, 10.0f), 35.0f, "wheel.speedPositiveErr", 0.01f);
    Check(VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(5.0f, -100.0f) >= 0.2f, "wheel.speedFloorApplied");
    Check(VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(100.0f, 0.0f) <= 55.0f, "wheel.speedClampMax");
}

inline void TestVehicleVisualPolicy(void (*Check)(bool, const char*), void (*CheckNear)(float, float, const char*, float)) {
    using gciv::policy::VehicleVisualPolicy;

    CheckNear(VehicleVisualPolicy::EstimateSteerBias(-45.0f, -6.0f), 0.5f,
              "Same steering input turns yaw the other way in reverse", 0.0001f);
    CheckNear(VehicleVisualPolicy::EstimateSteerBias(45.0f, -6.0f), -0.5f,
              "Reverse steering mirrors positive yaw", 0.0001f);
    CheckNear(VehicleVisualPolicy::EstimateSteerBias(45.0f, -0.5f), 0.0f,
              "Ignore steering noise while barely reversing", 0.0001f);
    CheckNear(VehicleVisualPolicy::EstimateSteerBias(90.0f, 0.5f), 0.0f,
              "vehVisual.steerStopped", 1e-4f);
    CheckNear(VehicleVisualPolicy::EstimateSteerBias(45.0f, 10.0f), 0.5f,
              "vehVisual.steerLeft", 1e-4f);
    CheckNear(VehicleVisualPolicy::EstimateSteerBias(-45.0f, 10.0f), -0.5f,
              "vehVisual.steerRight", 1e-4f);
    CheckNear(VehicleVisualPolicy::EstimateSteerBias(900.0f, 10.0f), 0.55f,
              "vehVisual.steerClampHigh", 1e-4f);
    CheckNear(VehicleVisualPolicy::EstimateSteerBias(-900.0f, 10.0f), -0.55f,
              "vehVisual.steerClampLow", 1e-4f);

    Check(VehicleVisualPolicy::ShouldShowBrakeLights(0.0f, 0.2f, 0.016f, true),
          "vehVisual.brakeIdleDriver");
    Check(!VehicleVisualPolicy::ShouldShowBrakeLights(0.0f, 0.0f, 0.016f, false),
          "vehVisual.brakeEmptyParked");
    Check(!VehicleVisualPolicy::ShouldShowBrakeLights(5.0f, 6.0f, 0.016f, true),
          "vehVisual.brakeAccelerating");
    Check(VehicleVisualPolicy::ShouldShowBrakeLights(20.0f, 10.0f, 0.5f, true),
          "vehVisual.brakeHardBraking");
    Check(!VehicleVisualPolicy::ShouldShowBrakeLights(20.0f, 10.0f, 0.0f, false),
          "vehVisual.brakeZeroDt");
}

inline void TestDriverSeatArbitrationPolicy(void (*Check)(bool, const char*)) {
    using namespace gciv::policy;
    // Host authoritative driver detection
    Check(DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 637u, -1, 950u, 1000u), "drv.host_auth");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 637u, 0, 950u, 1000u), "drv.host_pass");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 638u, -1, 950u, 1000u), "drv.diff_veh");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, false, 637u, -1, 950u, 1000u), "drv.host_foot");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, false, true, 637u, -1, 950u, 1000u), "drv.no_state");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(0u, true, true, 0u, -1, 950u, 1000u), "drv.net0");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 637u, -1, 1000u, 5000u), "drv.stale");
    Check(DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 637u, -1, 0xFFFFFF80u, 0x00000020u), "drv.wrap_fresh");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 637u, -1, 0xFFFFF000u, 0x00000100u), "drv.wrap_stale");

    // EvaluatePartnerInDriverSeat
    Check(DriverSeatArbitrationPolicy::EvaluatePartnerInDriverSeat(637u, true, true, 637u, -1, 950u, 1000u) ==
          DriverSeatArbitrationPolicy::PartnerDriverAction::YieldToPassenger, "drv.yield");
    Check(DriverSeatArbitrationPolicy::EvaluatePartnerInDriverSeat(637u, true, true, 637u, 0, 950u, 1000u) ==
          DriverSeatArbitrationPolicy::PartnerDriverAction::AllowLocalDrive, "drv.allow_when_host_pass");
    Check(DriverSeatArbitrationPolicy::EvaluatePartnerInDriverSeat(637u, true, true, 638u, -1, 950u, 1000u) ==
          DriverSeatArbitrationPolicy::PartnerDriverAction::AllowLocalDrive, "drv.allow_diff_veh");

    // Enter release & send & host accept guards
    Check(DriverSeatArbitrationPolicy::ShouldPartnerReleaseKinematicsOnEnter(false, true, false, false, false), "drv.enter_ok");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerReleaseKinematicsOnEnter(false, true, false, false, true), "drv.enter_host_auth");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerReleaseKinematicsOnEnter(false, true, false, true, false), "drv.enter_rem_drv");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerReleaseKinematicsOnEnter(false, true, true, false, false), "drv.enter_already_in");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerReleaseKinematicsOnEnter(true, true, false, false, false), "drv.enter_is_host");

    Check(DriverSeatArbitrationPolicy::ShouldPartnerSendVehicleUpdate(637u, true, false), "drv.send_ok");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerSendVehicleUpdate(637u, true, true), "drv.send_blocked");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerSendVehicleUpdate(637u, false, false), "drv.send_not_drv");
    Check(DriverSeatArbitrationPolicy::ShouldPartnerSendVehicleUpdate(0u, true, true), "drv.send_unsynced_ok");

    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(10, true, true, 10, -2, 1000, 1100),
          "an unknown seat cannot claim driver authority");
    Check(!DriverSeatArbitrationPolicy::ShouldHostAcceptPartnerVehicleUpdate(true, true), "drv.host_reject");
    Check(DriverSeatArbitrationPolicy::ShouldHostAcceptPartnerVehicleUpdate(true, false), "drv.host_accept_pass");
    Check(DriverSeatArbitrationPolicy::ShouldHostAcceptPartnerVehicleUpdate(false, false), "drv.host_accept_pcar");

    Check(!DriverSeatArbitrationPolicy::CanRemotePedEnterDriverSeat(true), "drv.rem_block_local_drv");
    Check(DriverSeatArbitrationPolicy::CanRemotePedEnterDriverSeat(false), "drv.rem_allow");
    Check(DriverSeatArbitrationPolicy::IsPartnerOriginatedNetId(0x80010001u), "drv.partner_origin");
    Check(!DriverSeatArbitrationPolicy::IsPartnerOriginatedNetId(637u), "drv.host_origin");
    Check(DriverSeatArbitrationPolicy::CooldownElapsed(0u, 100u, 400u), "drv.cd_init");
    Check(!DriverSeatArbitrationPolicy::CooldownElapsed(1000u, 1200u, 400u), "drv.cd_wait");
    Check(DriverSeatArbitrationPolicy::CooldownElapsed(0xFFFFFF00u, 0x00000100u, 400u), "drv.cd_wrap");
}

inline void TestHotReloadRidePolicy(void (*Check)(bool, const char*)) {
    using Ride = gciv::policy::HotReloadRidePolicy;
    constexpr uint32_t model = 0xC703DB5Fu;
    Check(Ride::CanRestoreHostRide(true, true, true, model, model), "hotReloadRide.sameHostStillInRide");
    Check(!Ride::CanRestoreHostRide(false, true, true, model, model), "hotReloadRide.promotedPartner");
    Check(!Ride::CanRestoreHostRide(true, false, true, model, model), "hotReloadRide.formerHostRejoinsAsPartner");
    Check(!Ride::CanRestoreHostRide(true, true, false, model, model), "hotReloadRide.playerExitedRide");
    Check(!Ride::CanRestoreHostRide(true, true, true, model, model + 1), "hotReloadRide.handleReusedForOtherModel");
    Check(Ride::CanReserveHostRideNetId(648u, false), "hotReloadRide.preserveRomanTaxiNetId");
    Check(!Ride::CanReserveHostRideNetId(648u, true), "hotReloadRide.rejectConflictingNetMapping");
    Check(!Ride::CanReserveHostRideNetId(0u, false), "hotReloadRide.rejectMissingNetId");
    Check(!Ride::CanReserveHostRideNetId(0x81000007u, false), "hotReloadRide.rejectPartnerOriginNetId");
    Check(Ride::NextHostNetIdAfterReload(100u, 724u, 648u) == 724u, "hotReloadRide.keepAllocatorWatermark");
    Check(Ride::NextHostNetIdAfterReload(100u, 0u, 648u) == 649u, "hotReloadRide.legacyReservedRideIsNotReallocated");
    Check(Ride::NextHostNetIdAfterReload(725u, 724u, 648u) == 725u, "hotReloadRide.neverRewindAllocator");
    Check(Ride::NextHostNetIdAfterReload(100u, 0x81000008u, 0x81000007u) == 100u,
          "hotReloadRide.ignorePartnerAllocatorRange");
}

inline void TestRideRoleHandoffPolicy(void (*Check)(bool, const char*)) {
    using Ride = gciv::policy::RideRoleHandoffPolicy;
    Check(Ride::CanPreserveRide(311u, 0u, 1759, 0), "roleRide.promotedWingmanKeepsNetId");
    Check(Ride::CanPreserveRide(311u, 311u, 1759, 1759), "roleRide.sameMappingIsIdempotent");
    Check(!Ride::CanPreserveRide(311u, 100u, 1759, 0), "roleRide.respectsExistingHostMapping");
    Check(!Ride::CanPreserveRide(311u, 0u, 1759, 2094), "roleRide.rejectsDifferentVehicleAtNetId");
    Check(!Ride::CanPreserveRide(0u, 0u, 1759, 0), "roleRide.givesUntrackedCarANewId");
    Check(!Ride::CanPreserveRide(311u, 0u, 0, 0), "roleRide.requiresOccupiedCar");
    Check(Ride::WasSharedWithNewHost(311u, 311u, 5000u, 5100u), "roleRide.demotedPeerRetainsSharedCar");
    Check(!Ride::WasSharedWithNewHost(311u, 100u, 5000u, 5100u), "roleRide.differentCarIsNotAdopted");
    Check(!Ride::WasSharedWithNewHost(311u, 311u, 5000u, 7600u), "roleRide.staleShareCannotClaimVehicle");
}

inline void TestVehicleOverrideLifecyclePolicy(void (*Check)(bool, const char*)) {
    using gciv::policy::VehicleOverrideLifecyclePolicy;
    using Action = VehicleOverrideLifecyclePolicy::ExpiryAction;

    // Fresh entry always keeps driving kinematics
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(true, false, false, false, true) == Action::KeepAndDriveKinematics,
          "vol.fresh_host");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, false, false, true) == Action::KeepAndDriveKinematics,
          "vol.fresh_partner");

    // Exact Tony F10 regression (car 637): Host-origin car stale while protectLocal=true
    // MUST release Host override only (never DeleteCar, never leave stale entry to snap back on exit)
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(true, false, true, false, true) == Action::ReleaseHostOverrideOnly,
          "vol.host_origin_stale_protected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(true, false, true, false, false) == Action::ReleaseHostOverrideOnly,
          "vol.host_origin_stale_unprotected");

    // Partner-origin car on Host: protected -> promote/release override; unprotected -> delete
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(true, true, true, false, true) == Action::ReleaseHostOverrideOnly,
          "vol.partner_origin_host_stale_protected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(true, true, true, false, false) == Action::DeleteAndErase,
          "vol.partner_origin_host_stale_unprotected");

    // Partner side: stale while protectLocal -> keep car alive WITHOUT stale snap-back kinematics
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, true, false, true) == Action::KeepProtectedNoKinematics,
          "vol.partner_stale_protected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, true, true, true) == Action::KeepProtectedNoKinematics,
          "vol.partner_stale_far_protected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, false, true, true) == Action::KeepAndDriveKinematics,
          "vol.partner_fresh_far_protected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, true, false, false) == Action::DeleteAndErase,
          "vol.partner_stale_unprotected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, false, true, false) == Action::DeleteAndErase,
          "vol.partner_far_unprotected");

    // Expiry durations: Host-origin override expires fast (1500ms); nearby Partner stays 12000ms
    Check(VehicleOverrideLifecyclePolicy::ExpiryMs(true, false, 5.0f, true) == 1500u,
          "vol.exp_host_origin");
    Check(VehicleOverrideLifecyclePolicy::ExpiryMs(true, true, 5.0f, false) == 12000u,
          "vol.exp_partner_origin_near");
    Check(VehicleOverrideLifecyclePolicy::ExpiryMs(false, false, 10.0f, false) == 12000u,
          "vol.exp_partner_near");
    Check(VehicleOverrideLifecyclePolicy::ExpiryMs(false, false, 50.0f, true) == 5000u,
          "vol.exp_partner_important");
    Check(VehicleOverrideLifecyclePolicy::ExpiryMs(false, false, 50.0f, false) == 3500u,
          "vol.exp_partner_ambient");
}

inline void TestPassengerEntryPolicy(void (*Check)(bool, const char*)) {
    using gciv::policy::PassengerEntryPolicy;

    // Teammate target selection
    Check(PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(1.3f, -1.0f), "pe.only_team");
    Check(PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(2.0f, 5.0f), "pe.team_closer");
    Check(PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(2.5f, 2.0f), "pe.within_tie_margin");
    Check(!PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(4.5f, 1.2f), "pe.other_closer");
    Check(!PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(7.0f, -1.0f), "pe.out_of_range");
    Check(!PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(std::numeric_limits<float>::quiet_NaN(), 2.0f), "pe.nan");

    // Redirect gating
    Check(PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, true, false, true, true, true), "pe.redir_ok");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(false, false, true, false, true, true, true), "pe.redir_disc");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, true, true, false, true, true, true), "pe.redir_inveh");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, false, false, true, true, true), "pe.redir_noctrl");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, true, true, true, true, true), "pe.redir_menu");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, true, false, false, true, true), "pe.redir_nopress");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, true, false, true, false, true), "pe.redir_notbest");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, true, false, true, true, false), "pe.redir_full");

    // Double-tap / moving snap
    Check(!PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(false, 0u, 1000u, 0.0f), "pe.first_tap_walk");
    Check(PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(true, 1000u, 2000u, 0.0f), "pe.double_tap_warp");
    Check(!PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(true, 1000u, 3600u, 0.0f), "pe.late_tap_walk");
    Check(!PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(false, 1000u, 1500u, 0.0f), "pe.diff_veh_walk");
    Check(PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(false, 0u, 1000u, 5.0f), "pe.moving_warp");
    Check(PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(true, 0xFFFFF800u, 0x00000100u, 0.0f), "pe.wrap_warp");

    // Synced ped seat reservation freshness + ambient vacate
    Check(PassengerEntryPolicy::IsSyncedPedReservingSeat(true, false, 737u, 0, 737u, 0u, 1000u, 2000u, true, false), "pe.res_mission");
    Check(!PassengerEntryPolicy::IsSyncedPedReservingSeat(true, true, 737u, 0, 737u, 0u, 1000u, 2000u, true, true), "pe.res_dead");
    Check(!PassengerEntryPolicy::IsSyncedPedReservingSeat(true, false, 737u, 0, 737u, 0u, 1000u, 5000u, true, true), "pe.res_stale");
    Check(!PassengerEntryPolicy::IsSyncedPedReservingSeat(true, false, 737u, 0, 737u, 0u, 1000u, 2000u, false, false), "pe.res_ambient_vacated");
    Check(PassengerEntryPolicy::IsSyncedPedReservingSeat(true, false, 737u, 0, 737u, 0u, 1000u, 2000u, false, true), "pe.res_ambient_inveh");

    // Safe seat preference
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(1u, 0x1u, true, false) == 0, "pe.2door_mission");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x7u, true, false) == 2, "pe.4door_mission_rr");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x3u, true, false) == 1, "pe.4door_mission_rl");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x1u, true, false) == 0, "pe.4door_mission_fr_fallback");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x7u, false, false) == 0, "pe.freeroam_fr");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x7u, false, true) == 2, "pe.freeroam_front_res_rr");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x7u, true, false, 1) == 1, "pe.requested_seat");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(0u, 0x0u, false, false) == -1, "pe.no_seats");
}

inline void TestVehiclePedSeatPolicy(void (*Check)(bool, const char*)) {
    using gciv::policy::VehiclePedSeatPolicy;
    using Act = VehiclePedSeatPolicy::PartnerVehiclePedAction;

    // Seat keys
    Check(VehiclePedSeatPolicy::MakeSeatKey(0u, -1) == 0ull, "vps.key_zero_veh");
    Check(VehiclePedSeatPolicy::MakeSeatKey(7021u, -2) == 0ull, "vps.key_onfoot");
    Check(VehiclePedSeatPolicy::MakeSeatKey(7021u, 8) == 0ull, "vps.key_oob");
    uint64_t kDrv = VehiclePedSeatPolicy::MakeSeatKey(7021u, -1);
    uint64_t kP0  = VehiclePedSeatPolicy::MakeSeatKey(7021u, 0);
    uint64_t kOth = VehiclePedSeatPolicy::MakeSeatKey(7022u, -1);
    Check(kDrv != 0ull && kP0 != 0ull && kDrv != kP0 && kDrv != kOth, "vps.key_distinct");

    // Host ambient driver netId reuse across 70-95m churn
    Check(VehiclePedSeatPolicy::ShouldHostReuseSeatNetId(false, 7021u, -1, 7297u, false), "vps.host_reuse_ambient");
    Check(!VehiclePedSeatPolicy::ShouldHostReuseSeatNetId(false, 7021u, -1, 7297u, true), "vps.host_no_steal_alive");
    Check(!VehiclePedSeatPolicy::ShouldHostReuseSeatNetId(true, 7021u, -1, 7297u, false), "vps.host_no_reuse_mission");
    Check(!VehiclePedSeatPolicy::ShouldHostReuseSeatNetId(false, 7021u, -2, 7297u, false), "vps.host_no_reuse_onfoot");
    Check(!VehiclePedSeatPolicy::ShouldHostReuseSeatNetId(false, 0u, -1, 7297u, false), "vps.host_no_reuse_zero_veh");

    // Partner seat winner deduplication
    Check(VehiclePedSeatPolicy::ShouldCandidateReplaceSeatWinner(2000u, false, 10u, 1500u, true, 99u), "vps.win_newer");
    Check(!VehiclePedSeatPolicy::ShouldCandidateReplaceSeatWinner(1500u, true, 99u, 2000u, false, 10u), "vps.win_older_loses");
    Check(VehiclePedSeatPolicy::ShouldCandidateReplaceSeatWinner(0x00000050u, false, 10u, 0xFFFFFFF0u, false, 99u), "vps.win_wrap");
    Check(VehiclePedSeatPolicy::ShouldCandidateReplaceSeatWinner(2000u, true, 10u, 2000u, false, 99u), "vps.win_high_prio_tie");
    Check(VehiclePedSeatPolicy::ShouldCandidateReplaceSeatWinner(2000u, false, 50u, 2000u, false, 49u), "vps.win_higher_netid_tie");

    // Partner Pass 3 vehicle ped verification
    Check(VehiclePedSeatPolicy::DecidePartnerVehiclePedAction(false, false, false, false) == Act::NotVehiclePed, "vps.act_onfoot");
    Check(VehiclePedSeatPolicy::DecidePartnerVehiclePedAction(true, false, false, false) == Act::DeleteAndDefer, "vps.act_missing_car");
    Check(VehiclePedSeatPolicy::DecidePartnerVehiclePedAction(true, true, false, true) == Act::DeleteAndDefer, "vps.act_human_blocked");
    Check(VehiclePedSeatPolicy::DecidePartnerVehiclePedAction(true, true, false, false) == Act::AttemptWarp, "vps.act_attempt_warp");
    Check(VehiclePedSeatPolicy::DecidePartnerVehiclePedAction(true, true, true, false) == Act::KeepInVehicle, "vps.act_keep_in_car");

    // Aligned Partner ped expiry (ambient vehicle ped < 3500ms car expiry!)
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(false, false, true, true, 5.0f, 20u) == 1500u, "vps.exp_unspawned");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, true, false, false, 5.0f, 52u) == 1500u, "vps.exp_dead_pressure");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, true, false, false, 5.0f, 20u) == 7000u, "vps.exp_dead_normal");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, false, false, true, 5.0f, 20u) == 2500u, "vps.exp_ambient_veh");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, false, true, true, 5.0f, 20u) == 12000u, "vps.exp_mission_near");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, false, true, true, 40.0f, 20u) == 6000u, "vps.exp_mission_far");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, false, false, false, 10.0f, 20u) == 4500u, "vps.exp_ambient_foot_near");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, false, false, false, 40.0f, 20u) == 3500u, "vps.exp_ambient_foot_far");
}

} // namespace gciv::tests
