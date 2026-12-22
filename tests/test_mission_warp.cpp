#include <vector>
#include "../src/shared/mission_warp_policy.hpp"

#include <cmath>
#include <cstdio>

using gciv::policy::MissionWarpPolicy;
using Plan = MissionWarpPolicy::Plan;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)

int main() {
    { // Regression (faustin2): warped onto the drop-off beside a lamp post, thrown onto its side.
        using W = MissionWarpPolicy;
        using L = W::Landing;
        CHECK(W::LandingStep(1.0f, 0.0f, 0.1f, 100, 0) == L::Watch);
        CHECK(W::LandingStep(0.1f, 0.4f, 0.5f, 900, 0) == L::Retry);
        CHECK(W::LandingStep(0.95f, 1.1f, 0.3f, 400, 1) == L::Retry);
        CHECK(W::LandingStep(0.1f, 0.4f, 0.5f, 900, W::kLandingTries) == L::Done);
        CHECK(W::LandingStep(0.1f, 0.0f, 12.0f, 900, 0) == L::Done);
        CHECK(W::LandingStep(1.0f, 0.0f, 0.0f, W::kWatchMs, 0) == L::Done);
        CHECK(std::fabs(W::UpZ(0.0f, 0.0f) - 1.0f) < 0.001f && std::fabs(W::UpZ(0.0f, 0.70711f)) < 0.001f);
        float dx = 0, dy = 0;
        W::LandingOffset(1, 0.0f, &dx, &dy);
        CHECK(std::fabs(dx + 1.5f) < 0.01f && std::fabs(dy) < 0.01f);
        W::LandingOffset(4, 0.0f, &dx, &dy);
        CHECK(std::fabs(dx - 3.0f) < 0.01f);
    }

    // On foot, free roam: plain warp.
    CHECK(MissionWarpPolicy::Decide({true, false, false, 0}) == Plan::Foot);
    // Driving mid-mission with the companion seated (followersLeftBehind 0): warp the car.
    CHECK(MissionWarpPolicy::Decide({true, true, true, 0}) == Plan::Vehicle);
    // Driving without a mission still moves the car (the player does not lose it).
    CHECK(MissionWarpPolicy::Decide({true, false, true, 0}) == Plan::Vehicle);
    // On foot in a mission with a companion following: refuse.
    CHECK(MissionWarpPolicy::Decide({true, true, false, 1}) == Plan::Refuse);
    // In a car while a companion stands outside: refuse.
    CHECK(MissionWarpPolicy::Decide({true, true, true, 2}) == Plan::Refuse);
    // Companions only matter during a mission.
    CHECK(MissionWarpPolicy::Decide({true, false, false, 1}) == Plan::Foot);
    // Partner keeps the old behaviour (their car is a replica of the Host's).
    CHECK(MissionWarpPolicy::Decide({false, true, true, 0}) == Plan::Foot);
    CHECK(MissionWarpPolicy::Decide({false, true, false, 3}) == Plan::Foot);

    // Regression (lilj1 run5): the Partner's avatar in his own Wingman car must not block the warp.
    CHECK(!MissionWarpPolicy::IsLeftBehind(true, false, 3.0f));   // Partner avatar, other car
    CHECK(!MissionWarpPolicy::IsLeftBehind(true, false, 0.0f));   // Partner avatar in the player's group
    CHECK(!MissionWarpPolicy::IsLeftBehind(false, true, 1.0f));   // Jacob seated in the warped car
    CHECK(MissionWarpPolicy::IsLeftBehind(false, false, 5.0f));   // Jacob on foot beside the car
    CHECK(!MissionWarpPolicy::IsLeftBehind(false, false, 200.0f)); // too far to be "with" the player

    float x, y, z, h; bool used;
    // Regression: the car must land on the blip, not on a road node 5.5 m away (stalled Little Jacob drop-off).
    MissionWarpPolicy::Destination(1815, 508, 28, true, 1809.5f, 507.9f, 28.2f, 90, 10, &x, &y, &z, &h, &used);
    CHECK(!used && x == 1815 && y == 508 && z == 28 && h == 90);
    // A node practically on the blip is fine.
    MissionWarpPolicy::Destination(100, 100, 5, true, 101, 100, 4, 45, 10, &x, &y, &z, &h, &used);
    CHECK(used && x == 101 && z == 4 && h == 45);
    // Far node: blip position, keep the car's heading.
    MissionWarpPolicy::Destination(100, 100, 5, true, 500, 100, 4, 45, 10, &x, &y, &z, &h, &used);
    CHECK(!used && x == 100 && y == 100 && z == 5 && h == 10);
    MissionWarpPolicy::Destination(100, 100, 5, false, 0, 0, 0, 45, 10, &x, &y, &z, &h, &used);
    CHECK(!used && x == 100 && h == 10);

    // Partner whose Host car is full but who drives his own Wingman car keeps it (moved beside the Host).
    CHECK(MissionWarpPolicy::KeepOwnCar(true, false, true));
    CHECK(!MissionWarpPolicy::KeepOwnCar(true, true, true));    // got a seat in the Host car
    CHECK(!MissionWarpPolicy::KeepOwnCar(true, false, false));  // on foot / passenger: old behaviour
    CHECK(!MissionWarpPolicy::KeepOwnCar(false, false, true));  // plain position regroup
    float bx, by;
    MissionWarpPolicy::BesideHost(100, 200, 30, 0, nullptr, 0, &bx, &by);       // heading north: gap lies to the south
    CHECK(std::fabs(bx - 100) < 0.01f && std::fabs(by - 193) < 0.01f);
    MissionWarpPolicy::BesideHost(100, 200, 30, 90, nullptr, 0, &bx, &by);      // heading west: gap lies to the east
    CHECK(std::fabs(bx - 107) < 0.01f && std::fabs(by - 200) < 0.01f);
    // Traffic behind the Host: the car goes to the next free spot, never into another car.
    const MissionWarpPolicy::CarSpot traffic[] = {{100, 191, 30}, {101, 187, 30}, {100, 179, 12}};
    MissionWarpPolicy::BesideHost(100, 200, 30, 0, traffic, 3, &bx, &by);
    CHECK(std::fabs(by - 179) < 0.01f);                          // the car on the road below is no obstacle
    std::vector<MissionWarpPolicy::CarSpot> jam;
    for (int i = 0; i < 12; ++i) jam.push_back({100, 200.0f - 5 * i, 30});
    MissionWarpPolicy::BesideHost(100, 200, 30, 0, jam.data(), jam.size(), &bx, &by);
    CHECK(std::fabs(by - 165) < 0.01f);                          // full street: farthest spot

    // Warped car: held until the ground is known, then placed on it; never held for ever.
    using SA = MissionWarpPolicy::SettleAction;
    CHECK(MissionWarpPolicy::SettleStep(false, 0, 31, 0) == SA::Wait);          // no collision yet
    CHECK(MissionWarpPolicy::SettleStep(true, 27.1f, 31, 100) == SA::Place);    // hovering 3.9 m up
    CHECK(MissionWarpPolicy::SettleStep(true, -20.0f, 31, 100) == SA::Wait);   // bogus ground far below
    CHECK(MissionWarpPolicy::SettleStep(true, 60.0f, 31, 100) == SA::Wait);     // roof above the probe
    CHECK(MissionWarpPolicy::SettleStep(false, 0, 31, MissionWarpPolicy::kSettleMaxMs) == SA::GiveUp);
    CHECK(MissionWarpPolicy::SettleStep(true, 27.1f, 31, MissionWarpPolicy::kSettleMaxMs) == SA::Place);

    // Objective on a living enemy: stop short of him, on the side the player comes from.
    CHECK(MissionWarpPolicy::IsMarked(101, 200, 30, 100, 200, 29));
    CHECK(!MissionWarpPolicy::IsMarked(108, 200, 30, 100, 200, 29));
    CHECK(!MissionWarpPolicy::IsMarked(100, 200, 40, 100, 200, 29));   // on the roof above
    CHECK(MissionWarpPolicy::StandOff(100, 200, 100, 340, &bx, &by));
    CHECK(std::fabs(bx - 100) < 0.01f && std::fabs(by - 240) < 0.01f);
    CHECK(!MissionWarpPolicy::StandOff(100, 200, 120, 210, &bx, &by)); // already there

    if (g_fail) return 1;
    std::printf("test_mission_warp: ALL PASS\n");
    if (gciv::policy::MissionWarpPolicy::FootOffset(false) != 1.8f ||
        gciv::policy::MissionWarpPolicy::FootOffset(true) >= 0.5f) {
        std::printf("FAIL: indoor regroup offset\n");
        return 1;
    }
    return 0;
}
