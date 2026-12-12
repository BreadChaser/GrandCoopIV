#include "../src/shared/vehicle_cleanup_policy.hpp"

#include <cassert>
#include <initializer_list>

int main() {
    using Cleanup = gciv::policy::VehicleCleanupPolicy;
    using Action = Cleanup::PedAction;

    assert(!Cleanup::CanRemoveCar(27.99f, 0, 0));
    assert(Cleanup::CanRemoveCar(28.0f, 0, 0));
    // Repeated passes over distant ambient traffic must never evict occupants.
    for (float distance : {28.0f, 38.0f, 400.0f}) {
        assert(!Cleanup::CanRemoveCar(distance, 42, 0));
        assert(!Cleanup::CanRemoveCar(distance, 0, 1));
        assert(!Cleanup::CanRemoveCar(distance, 42, 3));
        assert(!Cleanup::CanRemoveCar(distance, 0, UINT32_MAX));
        assert(Cleanup::CanRemoveCar(distance, 0, 0));
    }

    // Even orphaned corpses and pool pressure cannot override occupancy.
    for (bool ambient : {false, true}) {
        for (bool dead : {false, true}) {
            assert(Cleanup::ClassifyPed(true, ambient, false, dead, true) == Action::Keep);
        }
    }
    assert(Cleanup::ClassifyPed(false, true, false, false, false) == Action::Remove);
    assert(Cleanup::ClassifyPed(false, false, false, true, false) == Action::Remove);
    assert(Cleanup::ClassifyPed(false, false, true, true, true) == Action::Keep);
    assert(Cleanup::ClassifyPed(false, false, false, false, true) == Action::CheckDistance);
    assert(Cleanup::ClassifyPed(false, false, false, false, false) == Action::Keep);
}
