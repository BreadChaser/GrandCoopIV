#pragma once

// Outgoing local-player state capture, extracted from world_sync.hpp so both
// stay reviewable: the 20 Hz PlayerState snapshot builder and the single-frame
// BulletShot broadcast. No dependency on world_sync.hpp (no circular
// include): the sub-helper controllers are passed by reference and WorldSync
// keeps thin delegates with the original method names.

#include "../shared/car_entry_policy.hpp"
#include "../shared/first_person_policy.hpp"
#include "../shared/remote_anim_policy.hpp"
#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"
#include "cutscene_sync.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "remote_player_sync.hpp"
#include "vehicle_sync_helper.hpp"
#include "weapon_anim_sync.hpp"
#include "world_sync_ext.hpp"

#include <algorithm>
#include <cstdint>

namespace gciv {
namespace playerstate {

inline void SendLocalBulletShot(iv::Ped localPed, NetClient& net) {
    BulletShotPayload bs{};
    bs.shooterPlayerId = net.GetLocalPlayerId();
    iv::GetCurrentCharWeapon(localPed, &bs.weaponHash);
    iv::GetOffsetFromCharInWorldCoords(localPed, 0.15f, 0.65f, 0.45f, &bs.fromX, &bs.fromY, &bs.fromZ);
    ext::ComputeAimTarget(localPed, bs.toX, bs.toY, bs.toZ);
    net.SendUnreliable(MsgType::BulletShot, bs);
}

inline void SendLocalPlayerState(uint32_t nowMs, iv::Ped localPed, NetClient& net, bool isHost,
                                 CutsceneSyncController& cutscene, VehicleSyncHelper& vehicleSync,
                                 RemotePlayerSync& remoteSync, uint32_t lastLocalShotMs) {
    PlayerStatePayload ps{};
    ps.playerId    = net.GetLocalPlayerId();
    ps.timestampMs = nowMs;

    iv::GetCharModel(localPed, &ps.modelHash);
    iv::GetCurrentCharWeapon(localPed, &ps.weaponHash);
    iv::GetCharCoordinates(localPed, &ps.posX, &ps.posY, &ps.posZ);
    iv::GetCharVelocity(localPed, &ps.velX, &ps.velY, &ps.velZ);
    iv::GetCharHeading(localPed, &ps.heading);
    ext::ComputeAimTarget(localPed, ps.aimX, ps.aimY, ps.aimZ);

    uint32_t hp = 200, arm = 0;
    iv::GetCharHealth(localPed, &hp);
    iv::GetCharArmour(localPed, &arm);
    ps.health  = static_cast<int16_t>(std::min<uint32_t>(hp, 30000));
    ps.armor   = static_cast<int16_t>(std::min<uint32_t>(arm, 30000));
    ps.episode = static_cast<uint8_t>(IVHooks::Instance().GetCurrentEpisodeMemory());

    const bool inVeh = iv::IsCharInAnyCar(localPed);
    const bool localShotNow = iv::IsCharShooting(localPed) ||
        policy::AimShootAnimPolicy::IsShotLatched(lastLocalShotMs, nowMs);

    uint32_t flags = PF_EXPLICIT_ANIM;
    if (iv::IsCharDead(localPed))         flags |= PF_DEAD;
    if (iv::IsCharDucking(localPed))      flags |= PF_DUCKING;
    if (localShotNow)                     flags |= PF_SHOOTING;
    if (iv::IsCharInAir(localPed))        flags |= PF_JUMPING;
    if (iv::IsCharInMeleeCombat(localPed))flags |= PF_MELEE;
    {
        const iv::Player pid = iv::GetPlayerId();
        bool localAiming = false;
        if (!inVeh && policy::AimShootAnimPolicy::IsRangedFirearm(ps.weaponHash)) {
            localAiming = localShotNow ||
                          iv::IsPlayerTargettingAnything(pid) ||
                          iv::IsControlPressed(0u, 6u) ||
                          iv::IsControlPressed(0u, 87u);
        } else if (inVeh && policy::AimShootAnimPolicy::IsDriveByWeapon(ps.weaponHash)) {
            localAiming = localShotNow ||
                          iv::IsControlPressed(0u, 38u) ||
                          iv::IsControlPressed(0u, 183u);
        }
        if (localAiming) flags |= PF_AIMING;
    }
    if (cutscene.AnyActive()) flags |= PF_IN_CUTSCENE;

    float speed = 0.0f;
    iv::GetCharSpeed(localPed, &speed);
    if (speed > 4.2f)      flags |= PF_ON_FOOT_SPRINT;
    else if (speed > 1.8f) flags |= PF_ON_FOOT_RUN;

    ps.vehNetId  = 0;
    ps.seatIndex = -2;
    if (inVeh) {
        flags |= PF_IN_VEHICLE;
        iv::Vehicle veh = 0;
        iv::StoreCarCharIsInNoSave(localPed, &veh);
        if (iv::DoesVehicleExist(veh)) {
            ps.vehNetId = isHost ? vehicleSync.AllocateHostVehNetId(veh)
                                 : vehicleSync.GetNetIdForLocalVehicle(veh, false);
            iv::Ped drv = 0;
            iv::GetDriverOfCar(veh, &drv);
            if (drv == localPed) {
                ps.seatIndex = -1;
            } else {
                ps.seatIndex = 0;
                uint32_t maxP = 0;
                iv::GetMaximumNumberOfPassengers(veh, &maxP);
                for (uint32_t s = 0; s < std::min<uint32_t>(maxP, 8); ++s) {
                    iv::Ped occ = 0;
                    iv::GetCharInCarPassengerSeat(veh, s, &occ);
                    if (occ == localPed) {
                        ps.seatIndex = static_cast<int8_t>(s);
                        break;
                    }
                }
            }
        }
    }
    {
        // Announce a car entry or exit while its animation plays, so the copy on the other
        // screen animates at the same time instead of starting once this one is done.
        const bool gettingIn = iv::IsCharGettingInToACar(localPed);
        uint32_t targetNet = ps.vehNetId;
        if (!inVeh && gettingIn) {
            iv::Vehicle target = 0;
            iv::GetCarCharIsUsing(localPed, &target);
            if (iv::DoesVehicleExist(target)) {
                targetNet = isHost ? vehicleSync.AllocateHostVehNetId(target)
                                   : vehicleSync.GetNetIdForLocalVehicle(target, false);
            }
        }
        static policy::CarEntryPolicy::Tracker carTracker;
        const uint32_t carFlags = policy::CarEntryPolicy::Flags(carTracker,
            inVeh, inVeh && iv::IsCharSittingInAnyCar(localPed), gettingIn, targetNet);
        if (carFlags & policy::PF_ENTERING_CAR) {
            ps.vehNetId = targetNet;
            ps.seatIndex = -1;  // F takes the driver seat; a wrong guess is corrected once seated
        }
        flags |= carFlags;
    }
    if (!inVeh) {
        if (iv::IsPedInCover(localPed)) {
            flags |= PF_IN_COVER;
            Vec3Native head{};
            float px = 0, py = 0, pz = 0;
            iv::GetPedBonePosition(localPed, policy::FirstPersonPolicy::kHeadBoneId, 0.0f, 0.0f, 0.0f, &head);
            iv::GetCharCoordinates(localPed, &px, &py, &pz);
            if (policy::RemoteAnimPolicy::IsLowCover(head.z, pz)) flags |= policy::PF_LOW_COVER;
        }
        if (iv::IsPedClimbing(localPed)) flags |= PF_CLIMBING;
        if (iv::IsPedRagdoll(localPed)) flags |= PF_RAGDOLL;
        if (ReloadPlayback::Capture(localPed, ps.weaponHash)) flags |= PF_RELOADING;
    }
    ps.flags = flags;
    if (flags & PF_MELEE) ext::CaptureMeleeTarget(localPed, ps);
    remoteSync.Damage().WriteState(ps);
    net.SendUnreliable(MsgType::PlayerState, ps);
}

} // namespace playerstate
} // namespace gciv