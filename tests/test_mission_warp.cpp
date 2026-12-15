#include "../src/shared/mission_warp_policy.hpp"

#include <cstdio>

using gciv::policy::MissionWarpPolicy;
using Plan = MissionWarpPolicy::Plan;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)

int main() {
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

    float x, y, z; bool used;
    MissionWarpPolicy::Destination(100, 100, 5, true, 110, 100, 4, &x, &y, &z, &used);
    CHECK(used && x == 110 && z == 4);
    MissionWarpPolicy::Destination(100, 100, 5, true, 500, 100, 4, &x, &y, &z, &used);
    CHECK(!used && x == 100 && y == 100 && z == 5);
    MissionWarpPolicy::Destination(100, 100, 5, false, 0, 0, 0, &x, &y, &z, &used);
    CHECK(!used && x == 100);

    if (g_fail) return 1;
    std::printf("test_mission_warp: ALL PASS\n");
    return 0;
}
