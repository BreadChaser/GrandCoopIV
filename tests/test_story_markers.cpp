#include "../src/shared/mission_blip_policy.hpp"

#include <cstdio>

int main() {
    using gciv::policy::MissionBlipPolicy;
    int failures = 0;
    const auto check = [&failures](bool ok, const char* name) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", name);
            ++failures;
        }
    };

    check(MissionBlipPolicy::CanCapture(5u, false), "free-roam story giver captured");
    check(!MissionBlipPolicy::CanCapture(1u, false), "free-roam ambient category ignored");
    check(MissionBlipPolicy::CanCapture(1u, true), "mission blips captured");
    check(!MissionBlipPolicy::IsMissionObjective(5u, false), "story giver does not claim objective route");
    check(MissionBlipPolicy::IsMissionObjective(5u, true), "active mission blips remain objectives");
    check(MissionBlipPolicy::IsMissionObjective(0u, false), "waypoint remains a routed objective");
    check(MissionBlipPolicy::IsMissionObjective(8u, false), "pickup remains a routed objective");
    return failures == 0 ? 0 : 1;
}
