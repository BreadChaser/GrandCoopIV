#include "../src/shared/vehicle_authority_policy.hpp"
#include <cassert>
#include <set>

using gciv::policy::VehicleAuthority;
using Action = VehicleAuthority::Action;

int main() {
    const std::set<uint32_t> existing{0x80020001u, 0x80020002u};
    uint32_t sequence = 1;
    assert(VehicleAuthority::AllocateLocalId(2, sequence, existing) == 0x80020003u);
    assert(sequence == 4);

    VehicleAuthority ride;
    assert(ride.Receive(1, 100));
    assert(ride.Step(false, false) == Action::Playback);
    assert(ride.Step(false, true) == Action::Enter);
    assert(ride.Step(false, true) == Action::Enter);
    assert(ride.Step(true, false) == Action::TakeWheel);
    assert(ride.Receive(1, 150));
    assert(ride.Step(true, false) == Action::Drive);
    assert(ride.Step(false, false) == Action::Release);
    assert(!ride.Receive(1, 100));
    assert(!ride.Receive(1, 150));
    assert(ride.Step(false, false) == Action::Wait);
    assert(ride.Receive(1, 200));
    assert(ride.Step(false, false) == Action::Playback);
    assert(ride.Step(false, true) == Action::Enter);
    assert(ride.Step(false, false) == Action::Playback); // entry cancelled
    assert(ride.Step(true, false) == Action::TakeWheel); // direct seat swap
    assert(ride.Receive(2, 0xfffffff0u));
    assert(ride.Receive(2, 12));
    assert(!ride.Receive(2, 0xfffffff1u));

    // Host passenger accepts the partner driver's damage. Local drivers ignore echoes.
    assert(VehicleAuthority::ApplyDamage(true, 2, false));
    assert(!VehicleAuthority::ApplyDamage(true, 0, false));
    assert(!VehicleAuthority::ApplyDamage(true, 2, true));
    assert(!VehicleAuthority::ApplyDamage(false, 2, true));
    assert(VehicleAuthority::ApplyDamage(false, 0, false));
    assert(VehicleAuthority::SetEngine(0, 1000));
    assert(VehicleAuthority::SetEngine(1, 0));
    assert(VehicleAuthority::SetEngine(-1, 0));
    assert(VehicleAuthority::SetEngine(399, 401));
    assert(!VehicleAuthority::SetEngine(990, 1000));

    assert(VehicleAuthority::ForwardSpeed(0, 0, 0, 1, 0, -8) == -8);
    assert(VehicleAuthority::ForwardSpeed(0, 0, 0, 1, 8, 0) == 0);
    assert(VehicleAuthority::ForwardSpeed(0, 0, 1, 0, 0, -8) == 8);
    assert(VehicleAuthority::ForwardSpeed(0, 0, 0, 1, 0, 80) == 55);
}
