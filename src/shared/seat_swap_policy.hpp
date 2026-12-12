#pragma once

#include <cstdint>
#include "mission_seat_policy.hpp"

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
        Offer = 6,
    };

    static constexpr uint32_t kTimeoutMs = 8000u;

    // A timestamp sampled later in this frame must not wrap to a multi-day age.
    static uint32_t Elapsed(uint32_t start, uint32_t now) {
        const uint32_t age = now - start;
        return age > UINT32_MAX - 1000u ? 0u : age;
    }

    static bool RetryDue(uint32_t lastSent, uint32_t nowMs) {
        return Elapsed(lastSent, nowMs) >= 500u;
    }

    static bool IsLive(uint32_t startedAt, uint32_t nowMs) {
        return Elapsed(startedAt, nowMs) <= kTimeoutMs;
    }

    static bool IsTargeted(uint32_t target, uint32_t localId, uint32_t sender,
                           uint32_t expectedPeer, uint32_t vehicle, uint32_t expectedVehicle) {
        return target == localId && sender == expectedPeer && vehicle != 0u &&
               vehicle == expectedVehicle;
    }

    static bool IsValidPhase(uint8_t phase) { return phase <= Offer; }

    static bool IsPeerOccupancyVerified(bool stateFresh, bool stateMatches,
                                        bool pedExists, bool pedSeatMatches) {
        return stateFresh && stateMatches && pedExists && pedSeatMatches;
    }

    static bool CanStart(int localSeat, int remoteSeat, bool stationary, bool cutscene) {
        const auto passenger = [](int seat) { return seat >= 0 && seat < 8; };
        return stationary && !cutscene &&
            ((localSeat == Driver && passenger(remoteSeat)) ||
             (remoteSeat == Driver && passenger(localSeat)));
    }

    static bool AcceptStart(Phase message, int localSeat, int remoteSeat, bool busy) {
        return !busy && CanStart(localSeat, remoteSeat, true, false) &&
               ((message == Request && localSeat == Driver) ||
                (message == Offer && remoteSeat == Driver));
    }

    static bool CanExchange(uint16_t storyClaims, int passenger, int spareSeat) {
        return !MissionSeatPolicy::IsClaimed(storyClaims, Driver) &&
               !MissionSeatPolicy::IsClaimed(storyClaims, spareSeat >= 0 ? spareSeat : passenger);
    }

    static bool AcceptNext(uint8_t sent, Phase received) {
        switch (sent) {
            case Request: return received == NeedVacate || received == PeerSeated;
            case NeedVacate: return received == Vacated;
            case Vacated: return received == PeerSeated;
            case PeerSeated: return received == DriverTaken;
            case DriverTaken: case Confirmed: return received == Confirmed;
            default: return false;
        }
    }

    static bool CanDriverMoveToPassenger(bool localDriver, bool peerVacated,
                                         bool localVehicleValid, bool localCarStationary) {
        return localDriver && peerVacated && localVehicleValid && localCarStationary;
    }
};

} // namespace gciv::policy
