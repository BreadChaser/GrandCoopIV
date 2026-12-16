#pragma once

// Hot-reload ride handoff helpers, extracted from world_sync.hpp so both stay
// reviewable. No dependency on world_sync.hpp (no circular include): every
// cross-subsystem value is passed in by reference or as a plain argument, and
// WorldSync keeps thin delegates with the original method names.

#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"
#include "config.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "remote_player_sync.hpp"
#include "vehicle_sync_helper.hpp"

#include <cstdint>
#include <cstdio>

namespace gciv {
namespace reloadride {

inline void SaveReloadRideHandoff(bool isHotReload, bool isHost, bool resume,
                                  VehicleSyncHelper& vehicleSync,
                                  const RemotePlayer* host, uint32_t& nextNetId) {
    if (!isHotReload) {
        SetEnvironmentVariableA("GCIV_HOTRELOAD_RIDE", nullptr);
        return;
    }
    iv::Ped me = iv::GetLocalPlayerPed();
    iv::Vehicle localVeh = 0;
    uint32_t oldNetId = 0, modelHash = 0;
    int seatIdx = -2;
    int ridingWithHost = 0;
    if (iv::DoesCharExist(me) && iv::IsCharInAnyCar(me)) {
        iv::StoreCarCharIsInNoSave(me, &localVeh);
        if (iv::DoesVehicleExist(localVeh)) {
            iv::GetCarModel(localVeh, &modelHash);
            oldNetId = isHost ? vehicleSync.NetIdForHostHandle(localVeh)
                              : vehicleSync.GetNetIdForLocalVehicle(localVeh, false);
            iv::Ped drv = 0;
            iv::GetDriverOfCar(localVeh, &drv);
            if (drv == me) {
                seatIdx = -1;
            } else {
                uint32_t maxP = 0;
                iv::GetMaximumNumberOfPassengers(localVeh, &maxP);
                if (maxP > 8u) maxP = 8u;
                for (uint32_t s = 0; s < maxP; ++s) {
                    iv::Ped occ = 0;
                    iv::GetCharInCarPassengerSeat(localVeh, s, &occ);
                    if (occ == me) { seatIdx = static_cast<int>(s); break; }
                }
                if (seatIdx < 0) seatIdx = 0;
            }
            if (!isHost && oldNetId != 0) {
                if (host && host->hasState &&
                    (host->state.flags & PF_IN_VEHICLE) != 0 &&
                    host->state.vehNetId == oldNetId) {
                    ridingWithHost = 1;
                }
            }
            // Gently halt a passenger car during the ~1s hot-reload gap (never FreezeCarPosition)
            if (!resume && !isHost && seatIdx >= 0) {
                iv::SetCarForwardSpeed(localVeh, 0.0f);
            }
        }
    }
    char buf[128]{};
    std::snprintf(buf, sizeof(buf), "%u %d %u %u %d %d %d %d %u",
                  static_cast<unsigned>(GetTickCount()),
                  static_cast<int>(localVeh),
                  static_cast<unsigned>(oldNetId),
                  static_cast<unsigned>(modelHash),
                  seatIdx, ridingWithHost, 1, isHost ? 1 : 0,
                  static_cast<unsigned>(isHost ? nextNetId : 0u));
    SetEnvironmentVariableA("GCIV_HOTRELOAD_RIDE", buf);
}

inline void LoadReloadRideHandoff(const ClientConfig& cfg,
                                  ReloadRideHandoff& reloadRide, uint32_t& nextNetId) {
    reloadRide = ReloadRideHandoff{};
    char buf[128]{};
    DWORD n = GetEnvironmentVariableA("GCIV_HOTRELOAD_RIDE", buf, static_cast<DWORD>(sizeof(buf)));
    SetEnvironmentVariableA("GCIV_HOTRELOAD_RIDE", nullptr);
    if (n == 0 || n >= sizeof(buf)) return;

    unsigned savedTick = 0, oldNet = 0, model = 0, savedNextNet = 0;
    int vehH = 0, seat = -2, withHost = 0, fromHot = 0, wasH = 0;
    // The allocator watermark is optional when the previous payload predates it.
    if (std::sscanf(buf, "%u %d %u %u %d %d %d %d %u",
                    &savedTick, &vehH, &oldNet, &model, &seat, &withHost, &fromHot, &wasH,
                    &savedNextNet) < 8) {
        return;
    }
    uint32_t now = GetTickCount();
    if (static_cast<int32_t>(now - savedTick) < 0 || (now - savedTick) > 15000u) return;

    if (fromHot != 0 && wasH != 0) {
        nextNetId = policy::HotReloadRidePolicy::NextHostNetIdAfterReload(nextNetId, savedNextNet, oldNet);
    }

    if (fromHot && !wasH && cfg.cleanWorld && !IVHooks::Instance().IsLoadscreenShown()) {
        iv::SetCarDensityMultiplier(0.0f);
        iv::SetRandomCarDensityMultiplier(0.0f);
        iv::SetParkedCarDensityMultiplier(0.0f);
        iv::SetPedDensityMultiplier(0.0f);
        iv::SetScenarioPedDensityMultiplier(0.0f, 0.0f);
    }

    if (vehH != 0 && iv::DoesVehicleExist(static_cast<iv::Vehicle>(vehH))) {
        reloadRide.active            = true;
        reloadRide.fromHotReload     = (fromHot != 0);
        reloadRide.wasHost           = (wasH != 0);
        reloadRide.wasRidingWithHost = (withHost != 0);
        reloadRide.handle            = static_cast<iv::Vehicle>(vehH);
        reloadRide.oldVehNetId       = oldNet;
        reloadRide.modelHash         = model;
        reloadRide.seatIndex         = static_cast<int8_t>(seat);
        reloadRide.savedTickMs       = savedTick;
        reloadRide.initMs            = now;
        if (!reloadRide.wasHost) {
            iv::SetCarAsMissionCar(reloadRide.handle);
        }
        GCIV_LOG("WorldSync: Restored ride handoff across hot-reload (veh=%d net=%u seat=%d withHost=%d)",
                 reloadRide.handle, reloadRide.oldVehNetId, static_cast<int>(reloadRide.seatIndex),
                 reloadRide.wasRidingWithHost ? 1 : 0);
    }
}

inline void PreserveRoleHandoffRide(uint32_t nowMs, bool localIsHost,
                                    VehicleSyncHelper& vehicleSync,
                                    const RemotePlayer* host, uint32_t& nextNetId) {
    const iv::Ped localPed = iv::GetLocalPlayerPed();
    if (!iv::DoesCharExist(localPed) || !iv::IsCharInAnyCar(localPed)) return;
    iv::Vehicle ride = 0;
    iv::StoreCarCharIsInNoSave(localPed, &ride);
    if (!iv::DoesVehicleExist(ride)) return;
    if (localIsHost) {
        const uint32_t retainedId = vehicleSync.RetainPromotedHostRide(ride);
        nextNetId = policy::HotReloadRidePolicy::NextHostNetIdAfterReload(nextNetId, 0, retainedId);
        return;
    }

    if (host && host->hasState && (host->state.flags & PF_IN_VEHICLE) != 0) {
        vehicleSync.RetainDemotedHostRide(ride, host->state.vehNetId, host->lastStateMs, nowMs);
    }
}

inline void RestoreReloadedHostRide(uint32_t nowMs, iv::Ped localPed, bool localIsHost,
                                    ReloadRideHandoff& reloadRide,
                                    VehicleSyncHelper& vehicleSync) {
    reloadRide.active = false;
    if (!reloadRide.fromHotReload || nowMs - reloadRide.savedTickMs > 15000u) return;

    const iv::Vehicle ride = reloadRide.handle;
    const bool stillOccupied = iv::DoesVehicleExist(ride) && iv::IsCharInCar(localPed, ride);
    uint32_t currentModel = 0;
    if (stillOccupied) iv::GetCarModel(ride, &currentModel);
    if (!policy::HotReloadRidePolicy::CanRestoreHostRide(reloadRide.wasHost, localIsHost,
            stillOccupied, reloadRide.modelHash, currentModel)) return;

    if (vehicleSync.RestoreHostVehNetId(ride, reloadRide.oldVehNetId)) {
        GCIV_LOG("WorldSync: Restored Host ride handle=%d with netId=%u across hot-reload",
                 ride, reloadRide.oldVehNetId);
    }
}

} // namespace reloadride
} // namespace gciv