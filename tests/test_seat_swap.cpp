#include "../src/shared/seat_swap_policy.hpp"

#include <cstdio>

int main() {
    using gciv::policy::SeatSwapPolicy;
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok) { std::printf("FAIL %s\n", name); ++failures; }
    };
    using S = SeatSwapPolicy;
    for (int seat = 0; seat < 8; ++seat) {
        check(S::CanStart(seat, -1, true, false), "passenger starts");
        check(S::AcceptStart(S::Offer, seat, -1, false), "driver offers");
        check(S::AcceptStart(S::Request, -1, seat, false), "driver accepts passenger request");
        check(!S::AcceptStart(S::Request, -1, seat, true), "duplicate cannot reset pending swap");
    }
    check(S::CanExchange(0, 0, -1), "two seats without reservations");
    check(!S::CanExchange(1, 0, -1), "story passenger needs the vacated seat");
    check(S::CanExchange(1, 0, 1), "spare seat avoids story passenger");
    check(!S::CanExchange(2, 0, 1), "spare seat reserved");
    check(!S::CanExchange(256, 0, 1), "story driver reserved");
    check(!S::CanStart(-1, -2, true, false), "missing passenger");
    check(!S::CanStart(0, 1, true, false), "two passengers");
    check(!S::CanStart(-1, 0, false, false), "moving car");
    check(!S::CanStart(0, -1, true, true), "cutscene");
    check(S::AcceptNext(S::Request, S::PeerSeated), "spare seat");
    check(S::AcceptNext(S::Request, S::NeedVacate), "full car");
    check(S::AcceptNext(S::NeedVacate, S::Vacated), "driver sees exit");
    check(S::AcceptNext(S::Vacated, S::PeerSeated), "driver moved");
    check(S::AcceptNext(S::PeerSeated, S::DriverTaken), "passenger took wheel");
    check(S::AcceptNext(S::DriverTaken, S::Confirmed), "driver confirmed");
    check(S::AcceptNext(S::Confirmed, S::Confirmed), "passenger confirmed");
    check(!S::AcceptNext(S::DriverTaken, S::NeedVacate), "delayed exit ignored");
    check(!S::AcceptNext(S::Request, S::Confirmed), "premature success ignored");
    check(S::IsLive(1001, 1000), "offer accepted one millisecond after frame start");
    check(!S::RetryDue(1001, 1000), "no duplicate request in offer frame");
    check(!S::RetryDue(1001, 1500) && S::RetryDue(1001, 1501), "retry deadline");
    check(S::RetryDue(UINT32_MAX - 499, 0), "retry across clock wrap");
    check(S::IsLive(UINT32_MAX-500, 100), "clock wrap");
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
    return failures == 0 ? 0 : 1;
}
