#pragma once

#include "protocol.hpp"

#include <cstdint>

namespace gciv::policy {

// Extra PlayerState flag bits. The flags field is 32 bits and nothing filters unknown bits, so
// these travel without a wire change; clients that predate them simply ignore them.
// Without them the other screen only learned about a car entry or exit once the player was fully
// seated or fully out, so the copy started its own animation 1.5-2.5 s late (measured in the rig).
constexpr uint32_t PF_ENTERING_CAR = 1u << 17;  // on foot, playing the get-in animation; vehNetId/seat = target
constexpr uint32_t PF_EXITING_CAR  = 1u << 18;  // still PF_IN_VEHICLE, playing the get-out animation

struct CarEntryPolicy {
    // Sender. inCar is IS_CHAR_IN_ANY_CAR, seated IS_CHAR_SITTING_IN_ANY_CAR. An exit is only
    // announced after the player was seen seated in this vehicle, so a vehicle that never reports
    // "sitting" (or a half-finished entry) can never make the copy climb out.
    struct Tracker { bool wasSeated = false; };
    static uint32_t Flags(Tracker& t, bool inCar, bool seated, bool gettingIn, uint32_t targetNetId) {
        if (!inCar) {
            t.wasSeated = false;
            return gettingIn && targetNetId ? PF_ENTERING_CAR : 0u;
        }
        if (seated) t.wasSeated = true;
        return t.wasSeated && !seated && !gettingIn ? PF_EXITING_CAR : 0u;
    }

    // Receiver: the car the copy should be in or getting into (0 = none).
    static bool WantsCar(uint32_t flags) {
        if (flags & (PF_DEAD | PF_IN_CUTSCENE)) return (flags & PF_IN_VEHICLE) != 0;
        if (flags & PF_EXITING_CAR) return false;
        return (flags & (PF_IN_VEHICLE | PF_ENTERING_CAR)) != 0;
    }

    // An early entry only animates; it never warps the copy into a far or moving car or pulls an
    // occupant out. The real seat arrives with PF_IN_VEHICLE.
    static bool EntryOnly(uint32_t flags) {
        return (flags & PF_IN_VEHICLE) == 0 && (flags & PF_ENTERING_CAR) != 0;
    }

    // Sender is seated in a synced vehicle that has not streamed in on this screen yet:
    // keep the copy tracking the vehicle pose instead of sprinting on foot and snapping.
    static bool WaitingForVehicle(uint32_t flags, uint32_t vehNetId) {
        return (flags & PF_IN_VEHICLE) != 0 && (flags & PF_EXITING_CAR) == 0 && vehNetId != 0;
    }
};

} // namespace gciv::policy
