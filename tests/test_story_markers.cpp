#include "../src/shared/mission_blip_policy.hpp"
#include <algorithm>
#include <cassert>
#include <iterator>

int main() {
    using P = gciv::policy::MissionBlipPolicy;
    const auto captured = [](unsigned sprite) {
        return std::count(std::begin(P::kSprites), std::end(P::kSprites), sprite) == 1;
    };
    for (unsigned id : {0, 1, 2, 3, 4, 5, 8, 23, 26, 27, 28, 30, 56, 69})
        assert(captured(id));
    assert(!P::IsContact(5));
    assert(P::IsContact(28) && P::IsContact(69) && !P::IsContact(29)); // 29: a safehouse
    assert(!P::IsMissionObjective(28, false));
    assert(!P::IsMissionObjective(28, true));
    assert(P::IsMissionObjective(5, true));
    assert(P::IsMissionObjective(8, false));
    assert(!P::Duplicate(28, 8, 0.0f));
    assert(P::Duplicate(28, 28, 1.0f));
    assert(P::Duplicate(3, 4, 1.0f));
    assert(!P::Duplicate(3, 4, 3.0f));

    gciv::policy::RoutedMarker route; // "Logging On": the cafe's icon is not in the list, its route is
    assert(route.Marker() == 0 && !route.OnSet(5, false));
    assert(route.OnSet(5, true) && route.Marker() == 5 && !route.OnSet(5, true));
    assert(route.OnSet(6, true) && route.Marker() == 6);
    assert(!route.OnSet(5, false) && route.Marker() == 6);
    assert(route.OnSet(6, false) && route.Marker() == 0);
}
