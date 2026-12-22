#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace gciv::policy {

// F7 "Warp To Mission Objective": decides how the local player is moved so the warp cannot
// strand a mission companion (Little Jacob) or the mission car in the old place.
struct MissionWarpPolicy {
    // Sideways step (x and y) from the teammate when regrouping on foot. Indoors a full step can end
    // inside or behind a wall, and the player falls out of the map.
    static constexpr float FootOffset(bool indoors) { return indoors ? 0.35f : 1.8f; }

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

    // Does this group member / companion get stranded by the warp? Remote players (the Partner's
    // avatar on the Host, which may sit in the player's group or in his own Wingman car) are never
    // companions, and anyone seated in the car that is being warped comes along.
    static bool IsLeftBehind(bool isRemotePlayerPed, bool inWarpCar, float distance) {
        return !isRemotePlayerPed && !inWarpCar && distance <= kMaxFollowerDist;
    }

    // An objective blip that sits on a living enemy: warping onto it put the Host between armed
    // dealers and killed him in two seconds. The warp stops this far short, on the side he comes from.
    static constexpr float kOnBlipM = 3.0f;       // a ped this close to the blip is what it marks
    static constexpr float kStandOffM = 40.0f;
    static constexpr float kMinStandOffM = 22.0f; // a road node nearer than this is no safe spot

    static bool IsMarked(float px, float py, float pz, float bx, float by, float bz) {
        return std::fabs(pz - bz) < kOnBlipM && std::hypot(px - bx, py - by) < kOnBlipM;
    }

    // False when the player is already that close: no warp needed. Otherwise the spot to aim for.
    static bool StandOff(float bx, float by, float px, float py, float* ox, float* oy) {
        const float d = std::hypot(px - bx, py - by);
        if (d <= kStandOffM) return false;
        *ox = bx + (px - bx) / d * kStandOffM;
        *oy = by + (py - by) / d * kStandOffM;
        return true;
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


    // A car warped to a blip: the blip height is only a guess and the street under it has no collision
    // yet, so the car hung in the air for ~9 s (Partner: for ever). It is held still until the ground
    // under the target is known, then put on it.
    static constexpr float kProbeAbove = 2.0f;        // the ground is searched from this far above the target
    static constexpr float kMaxDrop = 40.0f;          // ground farther below than this is not the street
    static constexpr float kCarCentreAboveGround = 0.8f;
    static constexpr uint32_t kSettleStepMs = 50;
    static constexpr uint32_t kSettleMaxMs = 8000;    // give up (and let go of the car) after this

    enum class SettleAction { Wait, Place, GiveUp };

    static SettleAction SettleStep(bool groundFound, float groundZ, float probeZ, uint32_t elapsedMs) {
        if (groundFound && groundZ <= probeZ + 0.5f && groundZ >= probeZ - kMaxDrop) return SettleAction::Place;
        return elapsedMs >= kSettleMaxMs ? SettleAction::GiveUp : SettleAction::Wait;
    }

    // The exact spot can be blocked by a lamp post or a kerb: the physics then throws the car onto its
    // side. For a moment after landing it is watched, and stood up again a little to the side.
    static constexpr uint32_t kWatchMs = 2500;
    static constexpr float kTiltedUpZ = 0.7f;       // up vector's height: about 45 degrees over
    static constexpr float kThrownUpM = 0.8f;       // risen this far above where it was put
    static constexpr float kLeftSpotM = 8.0f;       // he drove off: leave the car alone
    static constexpr int   kLandingTries = 4;

    enum class Landing { Watch, Retry, Done };

    static float UpZ(float qx, float qy) { return 1.0f - 2.0f * (qx * qx + qy * qy); }

    static Landing LandingStep(float upZ, float riseM, float movedM, uint32_t sinceMs, int tries) {
        if (movedM > kLeftSpotM || sinceMs >= kWatchMs) return Landing::Done;
        if (upZ >= kTiltedUpZ && riseM <= kThrownUpM) return Landing::Watch;
        return tries < kLandingTries ? Landing::Retry : Landing::Done;
    }

    // Try n (1..kLandingTries): 1.5 m left, 1.5 m right, 3 m left, 3 m right of the street heading.
    static void LandingOffset(int n, float headingDeg, float* dx, float* dy) {
        const float r = headingDeg * 0.0174532925f;
        const float side = 1.5f * static_cast<float>((n + 1) / 2) * (n % 2 ? -1.0f : 1.0f);
        *dx = std::cos(r) * side;
        *dy = std::sin(r) * side;
    }

    // Partner side of a Host car warp / regroup: he wanted a seat in the Host's car but it is full and he
    // is driving his own (Wingman) car. Leaving him on foot 600 m from that car strands him, so the
    // regroup moves his car, with him in it, next to the Host's instead.
    static constexpr float kEscortGap = 7.0f;

    static constexpr bool KeepOwnCar(bool wantedHostCar, bool seatedInHostCar, bool drivingOwnCar) {
        return wantedHostCar && !seatedInHostCar && drivingOwnCar;
    }

    static constexpr int   kEscortTries = 5;         // spots tried, one kEscortGap farther back each
    static constexpr float kCarClearance = 5.5f;     // centre to centre, about one car length

    struct CarSpot { float x, y, z; };

    // The first free spot behind the Host along the street heading (degrees, game convention:
    // forward = (-sin h, cos h)). `others` are the cars already standing around; with every spot
    // taken the farthest one is used, which is no worse than landing in the car right behind him.
    static void BesideHost(float hx, float hy, float hz, float roadHeadingDeg, const CarSpot* others,
                           size_t count, float* ox, float* oy) {
        const float r = roadHeadingDeg * 0.0174532925f;
        for (int n = 1; n <= kEscortTries; ++n) {
            *ox = hx + std::sin(r) * kEscortGap * n;
            *oy = hy - std::cos(r) * kEscortGap * n;
            bool free = true;
            for (size_t i = 0; i < count && free; ++i) {
                const float dx = others[i].x - *ox, dy = others[i].y - *oy;
                free = dx * dx + dy * dy > kCarClearance * kCarClearance || std::fabs(others[i].z - hz) > 5.0f;
            }
            if (free) return;
        }
    }
};

} // namespace gciv::policy
