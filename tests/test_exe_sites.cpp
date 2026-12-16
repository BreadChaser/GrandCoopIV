#include "../src/shared/exe_sites.hpp"
#include <cassert>
#include <cstring>

int main() {
    using namespace gciv::exe_sites;
    static_assert(kBuildCount == 2, "both CE builds are listed");
    assert(std::strcmp(kBuilds[0].version, "1.2.0.59") == 0);  // the Steam build is tried first
    assert(std::strcmp(kBuilds[1].version, "1.2.0.43") == 0);
    // Regression: these were .43-only, so on 1.2.0.59 friendly fire, explosion capture, the
    // Partner mission-start guard and conversation pacing all stayed off.
    assert(kBuilds[0].damageCheck == 0x724300u && kBuilds[1].damageCheck == 0x723BF0u);
    assert(kBuilds[0].addExplosion == 0x666DA0u && kBuilds[1].addExplosion == 0x6666D0u);
    assert(kBuilds[0].missionNative == 0x7B1B70u && kBuilds[0].missionCheck == 0x7B3110u);
    assert(kBuilds[0].convDeadline == 0x5A7C0Eu && kBuilds[1].convDeadline == 0x5A772Eu);
    for (const Build& b : kBuilds) {
        assert(b.damageCheck && b.addExplosion && b.missionNative && b.missionCheck && b.convDeadline);
        assert(b.missionCheck > b.missionNative);
    }

    int calls = 0;
    const Build* hit = FirstAccepted([&](const Build& b) { ++calls; return b.damageCheck == 0x723BF0u; });
    assert(hit == &kBuilds[1] && calls == 2);
    calls = 0;
    hit = FirstAccepted([&](const Build&) { ++calls; return true; });
    assert(hit == &kBuilds[0] && calls == 1);
    assert(FirstAccepted([](const Build&) { return false; }) == nullptr);
    return 0;
}
