#pragma once

#include <cstdint>

namespace gciv::policy {

struct SeatSwapPolicy {
    static constexpr int Driver = -1;
    enum Phase : uint8_t {
        Request = 0,
        NeedVacate = 1,
        Vacated = 2,
        PeerSeated = 3,
        DriverTaken = 4,
        Confirmed = 5,
    };

    static constexpr uint32_t kTimeoutMs = 8000u;

    static bool IsLive(uint32_t startedAt, uint32_t nowMs) {
        return startedAt != 0u && nowMs - startedAt <= kTimeoutMs;
    }

    static bool IsTargeted(uint32_t target, uint32_t localId, uint32_t sender,
                           uint32_t expectedPeer, uint32_t vehicle, uint32_t expectedVehicle) {
        return target == localId && sender == expectedPeer && vehicle != 0u &&
               vehicle == expectedVehicle;
    }

    static bool IsValidPhase(uint8_t phase) { return phase <= Confirmed; }

    static bool IsPeerOccupancyVerified(bool stateFresh, bool stateMatches,
                                        bool pedExists, bool pedSeatMatches) {
        return stateFresh && stateMatches && pedExists && pedSeatMatches;
    }

    static bool CanStart(bool connected, bool selfPassenger, bool peerDriver,
                         bool sameVehicle, bool vehicleAlive, bool inMissionCutscene) {
        return connected && selfPassenger && peerDriver && sameVehicle && vehicleAlive &&
               !inMissionCutscene;
    }

    static bool CanDriverMoveToPassenger(bool localDriver, bool peerVacated,
                                         bool localVehicleValid, bool localCarStationary) {
        return localDriver && peerVacated && localVehicleValid && localCarStationary;
    }

    static bool CanBeginPassengerRequest(bool connected, bool peerInDriverSeat,
                                         bool vehicleAlive, bool vehicleStationary,
                                         bool cutsceneActive) {
        return connected && peerInDriverSeat && vehicleAlive && vehicleStationary && !cutsceneActive;
    }
};

} // namespace gciv::policy
