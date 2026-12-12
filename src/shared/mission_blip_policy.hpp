#pragma once

#include <cstdint>

namespace gciv::policy {

struct MissionBlipPolicy {
    static constexpr uint32_t kCarWashSprite = 91u;

    // Blip info type 5 is used for contact/story-giver map icons. These remain
    // useful in free roam, when there is no active mission flag to classify them.
    static constexpr uint32_t kStoryGiverInfoType = 5u;

    static constexpr bool CanCapture(uint32_t infoType, bool inMission) {
        return inMission || infoType == kStoryGiverInfoType;
    }

    static constexpr bool IsMissionObjective(uint32_t infoType, bool inMission) {
        return inMission || infoType == 0u || infoType == 8u;
    }

    static constexpr bool CanUseCarWash(bool inMission, bool hasObjective, int32_t hudColor) {
        // GTA IV reports HUD_COLOUR_YELLOW (10) for a scripted objective.
        return inMission && !hasObjective && hudColor == 10;
    }
};

} // namespace gciv::policy
