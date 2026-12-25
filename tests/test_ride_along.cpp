#include "../src/shared/ride_along_policy.hpp"

#include <cstdio>

int main() {
    using R = gciv::policy::RideAlongPolicy;
    int failures = 0;
    if (R::OnBack(false, false, 0, 100) != R::Back::Wait || R::OnBack(true, false, 5, 100) != R::Back::Wait ||
        R::OnBack(true, true, 5, 100) != R::Back::Seat || R::OnBack(true, true, 300, 100) != R::Back::Regroup ||
        R::OnBack(true, false, 5, R::kBackWindowMs) != R::Back::Drop) {
        std::puts("FAIL back in the car after a broken connection");
        ++failures;
    }
    auto check = [&](bool ok, const char* name) {
        if (!ok) { std::printf("FAIL %s\n", name); ++failures; }
    };

    R::Seating seated{true, true, true, 1.0f};
    R::Seating standingOutside{true, false, false, 2.5f};   // stale in-car flag, drawn outside
    R::Seating seatListedOutside{true, true, true, 9.0f};   // seat arrays say yes, ped is far away
    R::Seating enteringTask{true, false, true, 1.2f};

    check(R::IsTrulySeated(seated), "seated");
    check(!R::IsTrulySeated(standingOutside), "stale in-car flag is not riding");
    check(!R::IsTrulySeated(seatListedOutside), "seat listed but far away is not riding");
    check(!R::IsTrulySeated(enteringTask), "mid-entry is not riding");

    check(R::OnF8(true, 7, true, seated) == R::Press::AlreadyRiding, "seated: already riding");
    check(R::OnF8(true, 7, true, standingOutside) == R::Press::SeatNow, "outside: re-seat, no toast lie");
    check(R::OnF8(true, 7, true, R::Seating{}) == R::Press::SeatNow, "on foot: seat");
    check(R::OnF8(true, 7, false, R::Seating{}) == R::Press::WaitForCar, "no replica: wait, never silent");
    check(R::OnF8(true, 0, false, R::Seating{}) == R::Press::RequestWingman, "no net id: wingman");
    check(R::OnF8(false, 7, true, R::Seating{}) == R::Press::RequestWingman, "host on foot: wingman");

    check(R::NeedsEjectBeforeSeating(standingOutside, false), "eject stale ped");
    check(R::NeedsEjectBeforeSeating(R::Seating{false, false, false, 3.0f}, true), "eject from other car");
    check(!R::NeedsEjectBeforeSeating(R::Seating{}, false), "free ped needs no eject");
    check(!R::NeedsEjectBeforeSeating(seated, true), "seated ped is left alone");

    check(R::OnTick(true, false, 1000, 1500) == R::Wait::Keep, "keep waiting");
    check(R::OnTick(true, true, 1000, 1500) == R::Wait::TrySeat, "replica arrived");
    check(R::OnTick(true, false, 1000, 1000 + R::kPendingWindowMs) == R::Wait::GiveUp, "timeout");
    check(R::OnTick(false, true, 1000, 1500) == R::Wait::Cancel, "host left the car");
    check(R::OnTick(true, false, UINT32_MAX - 100, 100) == R::Wait::Keep, "clock wrap");
    check(R::OnTickAfterRegroup(true, true, true, false, 1000, 1500) == R::Wait::Keep, "seated so far: keep looking");
    check(R::OnTickAfterRegroup(true, true, false, false, 1000, 3000) == R::Wait::TrySeat, "fell out: seat him");
    check(R::OnTickAfterRegroup(true, true, true, true, 1000, 3300) == R::Wait::Cancel, "seated again: done, he may get out");
    check(R::OnTickAfterRegroup(true, true, true, false, 1000, 1000 + R::kWatchMs) == R::Wait::Cancel, "stayed in: done");
    check(R::OnTickAfterRegroup(true, false, false, false, 1000, 2000) == R::Wait::Keep, "vehicle still loading");
    check(R::OnTickAfterRegroup(false, true, false, false, 1000, 2000) == R::Wait::Cancel, "Host got out");
    check(R::RetryDue(0, 5) && !R::RetryDue(1000, 1100) && R::RetryDue(1000, 1250), "retry cadence");

    using S = gciv::policy::SceneRide;
    S boat;
    boat.Moved(1000, false);
    check(!boat.Tick(1100, false, true) && !boat.Tick(2000, false, false), "opening shot begins, still on foot");
    check(!boat.Tick(12000, true, false), "put into the boat, no control yet");
    check(boat.Tick(13000, true, true), "in control in the boat: the Partner gets in");
    check(!boat.Tick(13100, true, true), "only once");
    S own;
    own.Moved(1000, false);
    check(!own.Tick(1100, false, true) && !own.Tick(3200, false, true), "in control on foot");
    check(!own.Tick(4000, false, false) && !own.Tick(9000, true, false) && !own.Tick(9100, true, true), "a later ride is his own business");
    S already;
    already.Moved(1000, true);
    check(!already.Tick(2000, true, false) && !already.Tick(3000, true, true), "in the vehicle from the start: brought in at once");
    S got_out;
    got_out.Moved(1000, false);
    check(!got_out.Tick(2000, true, false) && !got_out.Tick(3000, false, false) && !got_out.Tick(4000, false, true), "out again before the end of the shot");
    S late;
    late.Moved(1000, false);
    check(!late.Tick(2000, true, false) && !late.Tick(1000 + S::kWindowMs, true, true), "too long ago");
    check(!S{}.Tick(5, true, true), "no mission moved him");

    if (failures == 0) std::printf("test_ride_along: ALL PASS\n");
    return failures == 0 ? 0 : 1;
}
