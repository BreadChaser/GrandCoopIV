#pragma once

#include <cstdint>
#include <string_view>

namespace gciv::policy {

struct MissionCombatObjectives {
    static constexpr uint32_t kDamageCreditMs = 1500;

    static bool AcceptVehicleHit(std::string_view script, bool queriedHost, bool vehicleExists,
                                 bool missionVehicle, uint32_t hitMs, uint32_t nowMs) {
        return (script == "roman7" || script == "vlad3") && queriedHost && vehicleExists &&
               missionVehicle && hitMs != 0 && nowMs - hitMs <= kDamageCreditMs;
    }

    static bool ShouldStreamPed(float hostDistance, float nearestPlayerDistance, bool missionPed) {
        return hostDistance <= 95.0f || (missionPed && nearestPlayerDistance <= 95.0f);
    }
};

} // namespace gciv::policy
