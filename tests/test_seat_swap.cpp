#include "../src/shared/seat_swap_policy.hpp"

#include <cstdio>

int main() {
    using gciv::policy::SeatSwapPolicy;
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok) { std::printf("FAIL %s\n", name); ++failures; }
    };
    check(SeatSwapPolicy::CanStart(true, true, true, true, true, false), "start.passenger_with_driver");
    check(!SeatSwapPolicy::CanStart(true, true, true, false, true, false), "start.same_vehicle_required");
    check(!SeatSwapPolicy::CanStart(true, false, true, true, true, false), "start.requester_must_be_passenger");
    check(!SeatSwapPolicy::CanStart(true, true, true, true, true, true), "start.cutscene_blocked");
    check(SeatSwapPolicy::IsTargeted(7, 7, 9, 9, 22, 22), "routing.exact_peer_and_vehicle");
    check(!SeatSwapPolicy::IsTargeted(0, 7, 9, 9, 22, 22), "routing.broadcast_rejected");
    check(!SeatSwapPolicy::IsTargeted(7, 7, 10, 9, 22, 22), "routing.unrelated_peer_rejected");
    check(!SeatSwapPolicy::IsTargeted(7, 7, 9, 9, 23, 22), "routing_wrong_vehicle_rejected");
    check(SeatSwapPolicy::CanDriverMoveToPassenger(true, true, true, true), "peer.vacated_stationary_car");
    check(!SeatSwapPolicy::CanDriverMoveToPassenger(true, false, true, true), "peer_waits_for_vacate");
    check(!SeatSwapPolicy::CanDriverMoveToPassenger(true, true, true, false), "peer_moving_car_blocked");
    check(SeatSwapPolicy::IsLive(100, 8100), "timeout.inclusive_deadline");
    check(!SeatSwapPolicy::IsLive(100, 8101), "timeout.expires");
    check(!SeatSwapPolicy::IsValidPhase(255), "phase.invalid_rejected");
    check(SeatSwapPolicy::IsPeerOccupancyVerified(true, true, true, true), "occupancy.verified");
    check(!SeatSwapPolicy::IsPeerOccupancyVerified(true, true, true, false), "occupancy.entity_seat_mismatch");
    check(!SeatSwapPolicy::IsPeerOccupancyVerified(false, true, true, true), "occupancy.stale_state_rejected");
    check(SeatSwapPolicy::CanBeginPassengerRequest(true, true, true, true, false), "request.stationary_verified_driver");
    check(!SeatSwapPolicy::CanBeginPassengerRequest(true, true, true, false, false), "request.moving_vehicle_blocked");
    check(!SeatSwapPolicy::CanBeginPassengerRequest(true, true, true, true, true), "request.cutscene_blocked");
    return failures == 0 ? 0 : 1;
}
