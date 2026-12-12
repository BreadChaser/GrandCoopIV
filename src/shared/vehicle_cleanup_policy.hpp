#pragma once

#include <cstdint>

namespace gciv::policy {

// Partner clean-world passes must never force an occupant out of traffic.
struct VehicleCleanupPolicy {
    static constexpr float kMinDistance = 28.0f;
    static constexpr bool CanRemoveCar(float distance, std::int32_t driver,
                                       std::uint32_t passengers) {
        return distance >= kMinDistance && driver == 0 && passengers == 0;
    }

    enum class PedAction { Keep, Remove, CheckDistance };

    static constexpr PedAction ClassifyPed(bool seated, bool ambient, bool inMission,
                                           bool dead, bool poolPressure) {
        if (seated) return PedAction::Keep;
        if (ambient) return PedAction::Remove;
        if (inMission) return PedAction::Keep;
        if (dead) return PedAction::Remove;
        return poolPressure ? PedAction::CheckDistance : PedAction::Keep;
    }
};

} // namespace gciv::policy
