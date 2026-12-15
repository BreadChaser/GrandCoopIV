#pragma once

#include <cmath>

namespace gciv::policy {

// F7 "Warp To Mission Objective": decides how the local player is moved so the warp cannot
// strand a mission companion (Little Jacob) or the mission car in the old place.
struct MissionWarpPolicy {
    enum class Plan {
        Foot,     // move only the player (on foot, nobody to leave behind)
        Vehicle,  // move the player's vehicle with everyone seated in it
        Refuse    // a companion would be left behind: show a toast, do nothing
    };

    struct Input {
        bool isHost = false;
        bool inMission = false;
        bool inVehicle = false;
        int  followersLeftBehind = 0; // group members / companions that are not in the player's vehicle
    };

    static constexpr float kMaxFollowerDist = 80.0f;  // farther group members are not "with" the player
    static constexpr float kMaxNodeSnap = 80.0f;      // a road node farther than this from the blip is ignored

    static Plan Decide(const Input& in) {
        if (in.isHost && in.inMission && in.followersLeftBehind > 0) return Plan::Refuse;
        if (in.isHost && in.inVehicle) return Plan::Vehicle;
        return Plan::Foot;
    }

    static constexpr const char* RefuseText() {
        return "Get in the mission car first - your companion would be left behind.";
    }

    // Destination for a vehicle: the closest road node when it lies near the blip, else the blip.
    static void Destination(float bx, float by, float bz, bool nodeFound, float nx, float ny, float nz,
                            float* ox, float* oy, float* oz, bool* usedNode) {
        const float d = std::sqrt((nx - bx) * (nx - bx) + (ny - by) * (ny - by));
        const bool use = nodeFound && d <= kMaxNodeSnap;
        *ox = use ? nx : bx;
        *oy = use ? ny : by;
        *oz = use ? nz : bz;
        if (usedNode) *usedNode = use;
    }
};

} // namespace gciv::policy
