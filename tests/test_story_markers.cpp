#include "../src/shared/mission_blip_policy.hpp"
#include <algorithm>
#include <cassert>
#include <iterator>

int main() {
    using P = gciv::policy::MissionBlipPolicy;
    const auto captured = [](unsigned sprite) {
        return std::count(std::begin(P::kSprites), std::end(P::kSprites), sprite) == 1;
    };
    for (unsigned id : {0, 1, 2, 3, 4, 5, 8, 23, 26, 27, 28, 30, 56})
        assert(captured(id));
    assert(!P::IsContact(5));
    assert(P::IsContact(28));
    assert(!P::IsMissionObjective(28, false));
    assert(!P::IsMissionObjective(28, true));
    assert(P::IsMissionObjective(5, true));
    assert(P::IsMissionObjective(8, false));
    assert(!P::Duplicate(28, 8, 0.0f));
    assert(P::Duplicate(28, 28, 1.0f));
    assert(P::Duplicate(3, 4, 1.0f));
    assert(!P::Duplicate(3, 4, 3.0f));
}
