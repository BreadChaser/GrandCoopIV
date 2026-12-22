#pragma once

#include <cstdint>

namespace gciv::policy {

struct MissionBlipPolicy {
    static constexpr uint32_t kCarWashSprite = 91u;

    // GET_FIRST_BLIP_INFO_ID iterates radar sprites (IV SDK eRadarSprite).
    // Keep objectives ahead of contacts when the 12-slot packet fills up.
    static constexpr uint32_t kFaustin = 28, kDimitri = 69;
    static constexpr uint32_t kSprites[] = {
        0, 1, 2, 3, 4, 5, 8, kFaustin, kDimitri, 27, 30, 56,
        23, 25, 26, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45
    };

    static constexpr bool IsContact(uint32_t sprite) {
        return sprite == 23 || sprite == kDimitri || (sprite >= 25 && sprite <= 28) ||
               (sprite >= 31 && sprite <= 45);
    }

    static constexpr bool IsMissionObjective(uint32_t sprite, bool inMission) {
        return !IsContact(sprite) && (inMission || sprite == 0 || sprite == 8);
    }

    static constexpr bool Duplicate(uint32_t a, uint32_t b, float distance) {
        return distance < 2.0f && (a == b || (!IsContact(a) && !IsContact(b)));
    }

    static constexpr bool CanUseCarWash(bool inMission, bool hasObjective, int32_t hudColor) {
        // GTA IV reports HUD_COLOUR_YELLOW (10) for a scripted objective.
        return inMission && !hasObjective && hudColor == 10;
    }
};

// The last marker a script switched a route on for, until it switches that one off.
class RoutedMarker {
public:
    bool OnSet(int32_t blip, bool on) { // true: changed
        const int32_t next = on ? blip : blip == marker_ ? 0 : marker_;
        const bool changed = next != marker_;
        marker_ = next;
        return changed;
    }
    int32_t Marker() const { return marker_; }

private:
    int32_t marker_ = 0;
};

} // namespace gciv::policy
