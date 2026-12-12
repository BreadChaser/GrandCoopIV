#include "../src/shared/ped_regroup_policy.hpp"

#include <cassert>

int main() {
    using Policy = gciv::policy::PedRegroupPolicy;
    using Action = Policy::RoomAction;

    // The four closest replicas existed 2–5 m from the partner in the shop.
    // Only borrow the player's room for an unassigned replica in that interior.
    assert(Policy::NearMissionPed(true, false, 5.f, -0.8f));
    assert(!Policy::NearMissionPed(false, false, 5.f, 0.f));
    assert(!Policy::NearMissionPed(true, true, 5.f, 0.f));
    assert(!Policy::NearMissionPed(true, false, 9.f, 0.f));
    assert(!Policy::NearMissionPed(true, false, 5.f, 3.f));
    assert(!Policy::NearMissionPed(true, false, 5.f, -3.f));
    assert(Policy::Room(0, 0, 33, 17, 17) == Action::Bind);
    assert(Policy::Room(0, 0, 33, 17, 18) == Action::Keep);
    assert(Policy::Room(0, 0, 33, 0, 0) == Action::Keep);
    assert(Policy::Room(0, 0, 0, 17, 17) == Action::Keep);
    assert(Policy::Room(0, 42, 33, 17, 17) == Action::Keep);
    assert(Policy::Room(33, 33, 33, 17, 17) == Action::Keep);
    assert(Policy::Room(33, 33, 33, 17, 0) == Action::Clear);
    assert(Policy::Room(33, 33, 0, 0, 0) == Action::Clear);
    assert(Policy::Room(33, 33, 42, 17, 17) == Action::Clear);
    assert(Policy::Room(33, 42, 0, 0, 0) == Action::Keep);

    // All five slots can be occupied when a regroup makes previous requests
    // ineligible. Only a candidate actually waiting for its model keeps one.
    unsigned slots = 5;
    for (unsigned model = 1; model <= 5; ++model)
        if (Policy::ReleaseStream(model, model == 5)) --slots;
    assert(slots == 1);
    assert(!Policy::ReleaseStream(0, false));
}
