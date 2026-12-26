#pragma once

#include "mission_seat_policy.hpp"
#include "sync_policies.hpp"

namespace gciv::policy {

struct VehicleSeatPolicy {
    // Someone who slid over on the Host (a mission friend making room at the wheel) sits in the right car but in
    // the wrong seat here, and keeps the Host's own copy out of it. He moves once his new seat is free.
    static constexpr uint32_t kChangeSeatRetryMs = 1000;
    // `sitting`: truly, not being dragged out (the wheel is free then already, but his robber's).
    // `wanted`: the own player is getting in there.
    static bool ChangeSeat(bool sitting, bool seatIsEmpty, bool wanted, uint32_t lastTryMs, uint32_t nowMs) {
        return sitting && seatIsEmpty && !wanted && (lastTryMs == 0 || nowMs - lastTryMs >= kChangeSeatRetryMs);
    }

    // A story actor can reserve a seat before streaming in. An ambient actor's
    // last packet must never evict a player after the actor has changed seats.
    template<class OccupiesSeat>
    static uint16_t SyncedPedClaim(const SyncedPedData& ped, uint32_t vehicleNetId,
                                   uint32_t lastRecvMs, uint32_t nowMs, OccupiesSeat occupies) {
        const bool mission = (ped.flags & NPF_MISSION_PED) != 0;
        const int seat = ped.seatIndex;
        const uint16_t bit = MissionSeatPolicy::SeatBit(seat);
        if (!bit || !vehicleNetId || ped.vehNetId != vehicleNetId) return 0;
        const bool riding = (ped.flags & NPF_IN_VEHICLE) != 0;
        const bool dead = (ped.flags & NPF_DEAD) != 0;
        if (seat == MissionSeatPolicy::kDriver) {
            return mission && riding && !dead &&
                   nowMs - lastRecvMs <= PassengerEntryPolicy::kSyncedPedReserveFreshMs ? bit : 0;
        }
        const bool seated = !mission && riding && !dead && occupies(seat);
        return PassengerEntryPolicy::IsSyncedPedReservingSeat(
            riding, dead, ped.vehNetId, ped.seatIndex, vehicleNetId, static_cast<uint32_t>(seat),
            lastRecvMs, nowMs, mission, seated) ? bit : 0;
    }
};

} // namespace gciv::policy
