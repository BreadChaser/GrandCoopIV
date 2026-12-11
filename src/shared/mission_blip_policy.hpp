#pragma once

#include <cstdint>

namespace gciv::policy {

struct MissionBlipPolicy {
    static constexpr uint32_t kCarWashSprite = 91u;

    static constexpr bool CanUseCarWash(bool inMission, bool hasObjective, int32_t hudColor) {
        // GTA IV reports HUD_COLOUR_YELLOW (10) for a scripted objective.
        return inMission && !hasObjective && hudColor == 10;
    }
};

} // namespace gciv::policy
