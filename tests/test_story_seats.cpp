#include "shared/vehicle_seat_policy.hpp"

#include <cassert>

using namespace gciv;
using namespace gciv::policy;

int main() {
    SyncedPedData ped{};
    ped.flags = NPF_IN_VEHICLE;
    ped.vehNetId = 42;
    ped.seatIndex = 0;
    int checks = 0;
    auto claim = [&](int localSeat, uint32_t now = 1100u) {
        return VehicleSeatPolicy::SyncedPedClaim(ped, 42, 1000, now, [&](int seat) {
            ++checks;
            return seat == localSeat;
        });
    };

    // Partner occupies the only bike passenger seat. The old passenger now
    // rides elsewhere, or has moved to another seat in a larger car.
    assert(claim(MissionSeatPolicy::kNoSeat) == 0);
    assert(claim(1) == 0);
    assert(claim(0) == 1);
    assert(checks == 3);

    checks = 0;
    ped.flags |= NPF_MISSION_PED;
    const auto story = claim(MissionSeatPolicy::kNoSeat);
    assert(MissionSeatPolicy::IsClaimed(story, 0));
    assert(MissionSeatPolicy::AlternatePassenger(1, story) == MissionSeatPolicy::kNoSeat);
    assert(MissionSeatPolicy::AlternatePassenger(3, story) == 2);
    assert(claim(0, 3500) == 1);
    assert(claim(0, 3501) == 0);
    ped.seatIndex = -1;
    assert(claim(0) == MissionSeatPolicy::kDriverBit);
    ped.flags = NPF_IN_VEHICLE;
    assert(claim(-1) == 0);
    ped.seatIndex = 8;
    assert(claim(8) == 0);
    ped.seatIndex = 0;
    ped.vehNetId = 43;
    assert(claim(0) == 0);
    ped.vehNetId = 42;
    ped.flags |= NPF_DEAD;
    assert(claim(0) == 0);
    assert(checks == 0);
}
