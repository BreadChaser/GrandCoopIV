#include "../src/shared/mission_fade_policy.hpp"

#include <cstdlib>
#include <iostream>

namespace {
void Check(bool ok, const char* name) {
    if (!ok) {
        std::cerr << "FAIL: " << name << '\n';
        std::exit(1);
    }
}
}

int main() {
    gciv::policy::MissionFadePolicy fade;
    Check(!fade.Observe(100, true, true), "cutscene fade ignored");
    Check(!fade.Observe(10000, true, true), "long cutscene fade ignored");
    Check(!fade.Observe(10100, true, false), "post-cutscene fade starts fresh");
    Check(!fade.Observe(11000, true, false), "gameplay fade below threshold");
    Check(!fade.Observe(11900, true, false), "gameplay fade still below threshold");
    Check(!fade.Observe(12800, true, false), "gameplay fade approaches threshold");
    Check(fade.Observe(13600, true, false), "continuous gameplay fade reported");
    Check(!fade.Observe(13700, true, false), "report emitted once per fade");

    fade.Reset();
    Check(!fade.Observe(200, true, false), "first faded observation starts timer");
    Check(!fade.Observe(1201, true, false), "observation gap starts fresh timer");
    Check(!fade.Observe(1700, true, false), "gap time is not counted");
    Check(!fade.Observe(4700, true, false), "second gap starts fresh");
    Check(!fade.Observe(5600, true, false), "post-gap duration below threshold");
    Check(!fade.Observe(6600, true, false), "post-gap duration remains below threshold");
    Check(!fade.Observe(7600, true, false), "fade after gap approaches threshold");
    Check(fade.Observe(8200, true, false), "fade after gap eventually reported");

    fade.Reset();
    Check(!fade.Observe(500, true, false), "fade timer starts");
    Check(!fade.Observe(1000, false, false), "fade in resets timer");
    Check(!fade.Observe(4500, true, false), "new fade starts fresh");
    Check(!fade.Observe(5400, true, false), "new fade below threshold");
    Check(!fade.Observe(6300, true, false), "new fade still below threshold");
    Check(!fade.Observe(7200, true, false), "new fade approaches threshold");
    Check(fade.Observe(8100, true, false), "new continuous fade reports");
    return 0;
}
