#include "../src/shared/playtest_script_policy.hpp"
#include <cassert>
#include <string>

int main() {
    using P = gciv::policy::PlaytestScriptPolicy;
    assert(P::ParseName("brucie1\n") == "brucie1");
    assert(P::ParseName("  Roman5\r\nignored") == "roman5");
    assert(P::ParseName("jacob_1 # comment") == "jacob_1");
    assert(P::ParseName("") == "");
    assert(P::ParseName("../evil") == "");
    assert(P::ParseName("name.sco") == "");
    assert(P::ParseName(std::string(31, 'a')) == std::string(31, 'a'));
    assert(P::ParseName(std::string(32, 'a')) == "");

    float x = 0, y = 0, z = 0;
    assert(P::ParseCoords("893.5 -497 19.25\n", x, y, z) && x == 893.5f && y == -497.0f && z == 19.25f);
    assert(!P::ParseCoords("893 -497", x, y, z));
    assert(!P::ParseCoords("nan 1 2", x, y, z));
    assert(!P::ParseCoords("99999 0 0", x, y, z) && x == 893.5f);

    assert(!P::TimedOut(0, 100000));
    assert(!P::TimedOut(1000, 1000 + P::LoadTimeoutMs - 1));
    assert(P::TimedOut(1000, 1000 + P::LoadTimeoutMs));
    assert(P::TimedOut(0xFFFFF000u, 0xFFFFF000u + P::LoadTimeoutMs)); // wraps
    return 0;
}
