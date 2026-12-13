#include "../src/shared/ped_regroup_policy.hpp"

#include <cassert>

int main() {
    using Policy = gciv::policy::PedRegroupPolicy;
    using Action = Policy::RoomAction;

    using Room = gciv::policy::ModelSwapRoom;
    const Room original{8711, 0xA21B9BAEu, 892.44f, -499.80f, 19.43f};
    auto recover = [](Room& room, bool safe, unsigned interior, unsigned key, unsigned lookup,
                      float x = 892.47f) {
        return room.TakeRepair(safe, interior, key, lookup, x, -499.59f, 19.42f);
    };
    auto room = original;
    assert(recover(room, true, 0, 0, 8711) == original.key);
    assert(!recover(room, true, 0, 0, 8711));
    room = {};
    assert(!recover(room, true, 0, 0, 0));
    room = original;
    assert(!recover(room, false, 0, 0, 8711));
    room = original;
    assert(!recover(room, true, 0, 123, 8711));
    room = original;
    assert(!recover(room, true, 8711, 0, 8711));
    room = original;
    assert(!recover(room, true, 0, 0, 9222));
    room = original;
    assert(!recover(room, true, 0, 0, 8711, 895.f));

    using Retry = gciv::policy::IndoorWalkRetry;
    Retry retry;
    const Retry::Point stuck{790.83f, -534.58f, 7.54f}, goal{795.92f, -540.64f, 7.52f};
    assert(!retry.Stalled(100, 45, stuck, goal));
    assert(!retry.Stalled(1400, 30, stuck, goal));
    assert(retry.Stalled(2700, 50, stuck, goal));
    assert(!retry.Stalled(4000, 50, stuck, goal));
    assert(!retry.Stalled(5300, 500, stuck, goal));
    assert(!retry.Stalled(6600, 50, stuck, goal));
    assert(!retry.Stalled(7900, 50, stuck, goal));
    assert(!retry.Stalled(9200, 50, {791.6f, -535.f, 7.54f}, goal));
    assert(!retry.Stalled(10500, 50, stuck, goal));
    assert(!retry.Stalled(11800, 50, stuck, goal));
    assert(!retry.Stalled(13100, 50, stuck, {795.f, -540.f, 7.52f}));
    assert(!retry.Stalled(14400, 50, stuck, goal));
    assert(!retry.Stalled(15700, 50, stuck, goal));
    assert(!retry.Stalled(19000, 50, stuck, goal));
    assert(!retry.Stalled(20300, 50, stuck, goal));
    assert(!retry.Stalled(21600, 50, stuck, {795.f, -540.f, 10.f}));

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
