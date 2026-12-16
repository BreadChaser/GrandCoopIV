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

    assert(!P::TimedOut(0, 100000));
    assert(!P::TimedOut(1000, 1000 + P::LoadTimeoutMs - 1));
    assert(P::TimedOut(1000, 1000 + P::LoadTimeoutMs));
    assert(P::TimedOut(0xFFFFF000u, 0xFFFFF000u + P::LoadTimeoutMs)); // wraps
    return 0;
}
