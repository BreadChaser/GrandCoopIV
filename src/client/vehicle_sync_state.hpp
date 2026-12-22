#pragma once

#include "../shared/protocol.hpp"
#include "../shared/vehicle_authority_policy.hpp"
#include "../shared/vehicle_extras_policy.hpp"
#include "iv_natives.hpp"
#include "vehicle_dents_sync.hpp"
#include "world_sync_ext.hpp"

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
    policy::ReplicaParts parts;
    policy::VehicleAuthority::Dents dents;
    policy::VehicleExtras extras;     // applied to extrasFor
    iv::Vehicle       extrasFor = 0;
    VehicleDentsSync::Applied dentsDone;
    policy::DoorReconcilePolicy doors;
    uint8_t           lastBrokenWindowMask = 0;
    policy::VehicleAuthority authority;
    bool              damagePending = false;
    uint32_t          localDriveStartMs = 0;
    bool              localDriveLogged = false;
    float             localDriveStartX = 0.0f;
    float             localDriveStartY = 0.0f;
    bool              spawnedBySync = false;
    bool              borrowedRoleRide = false;
    bool              loadCollisionPinned = false;
    bool              correctingSlide = false;
    policy::VehicleTimeline timeline;
    ext::VehiclePoseRing poses;
};

struct ReloadRideHandoff {
    bool        active            = false;
    bool        fromHotReload     = false;
    bool        wasHost           = false;
    bool        wasRidingWithHost = false;
    iv::Vehicle handle            = 0;
    uint32_t    oldVehNetId       = 0;
    uint32_t    modelHash         = 0;
    int8_t      seatIndex         = -2;
    uint32_t    savedTickMs       = 0;
    uint32_t    initMs            = 0;
};

struct DemotedRideHandoff {
    iv::Vehicle handle = 0;
    uint32_t netId = 0;
    uint32_t startedMs = 0;

    bool Available(uint32_t nowMs) const {
        return netId != 0 &&
               (nowMs - startedMs) <= policy::DriverSeatArbitrationPolicy::kHostStateFreshMs &&
               iv::DoesVehicleExist(handle);
    }
};

struct HostVehKinPrev {
    float    lastHeading = 0.0f;
    float    lastSpeed   = 0.0f;
    uint32_t lastMs      = 0;
};

} // namespace gciv
