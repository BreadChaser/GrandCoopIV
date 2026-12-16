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
    // Drop-off locates in story scripts are only a few metres wide: a car parked on the nearest road
    // node 5 m from the blip never triggers them (the mission just waits). So the car goes onto the
    // blip itself; a road node only supplies the heading, and the position only if it is that close.
    static constexpr float kNodePosSnap = 1.5f;      // node this near the blip is as good as the blip
    static constexpr float kMaxNodeHeadingDist = 80.0f; // farther nodes say nothing about the street here

    static Plan Decide(const Input& in) {
        if (in.isHost && in.inMission && in.followersLeftBehind > 0) return Plan::Refuse;
        if (in.isHost && in.inVehicle) return Plan::Vehicle;
        return Plan::Foot;
    }

    static constexpr const char* RefuseText() {
        return "Get in the mission car first - your companion would be left behind.";
    }

    // Destination for a vehicle: always the blip (node only when practically on it), plus the heading
    // to use: the node's when one is near the blip, else the vehicle's current one.
    static void Destination(float bx, float by, float bz, bool nodeFound, float nx, float ny, float nz,
                            float nodeHeading, float carHeading,
                            float* ox, float* oy, float* oz, float* oheading, bool* usedNode) {
        const float d = std::sqrt((nx - bx) * (nx - bx) + (ny - by) * (ny - by));
        const bool snap = nodeFound && d <= kNodePosSnap;
        *ox = snap ? nx : bx;
        *oy = snap ? ny : by;
        *oz = snap ? nz : bz;
        *oheading = (nodeFound && d <= kMaxNodeHeadingDist) ? nodeHeading : carHeading;
        if (usedNode) *usedNode = snap;
    }

    // Partner side of a Host car warp / regroup: he wanted a seat in the Host's car but it is full and he
    // is driving his own (Wingman) car. Leaving him on foot 600 m from that car strands him, so the
    // regroup moves his car, with him in it, next to the Host's instead.
    static constexpr float kEscortGap = 7.0f;

    static constexpr bool KeepOwnCar(bool wantedHostCar, bool seatedInHostCar, bool drivingOwnCar) {
        return wantedHostCar && !seatedInHostCar && drivingOwnCar;
    }

    // A spot kEscortGap metres behind the Host along the street heading (degrees, game convention:
    // forward = (-sin h, cos h)).
    static void BesideHost(float hx, float hy, float roadHeadingDeg, float* ox, float* oy) {
        const float r = roadHeadingDeg * 0.0174532925f;
        *ox = hx + std::sin(r) * kEscortGap;
        *oy = hy - std::cos(r) * kEscortGap;
    }
};

} // namespace gciv::policy
