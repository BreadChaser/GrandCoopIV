#include "../src/shared/vehicle_authority_policy.hpp"
#include <cassert>
#include <set>

using gciv::policy::VehicleAuthority;
using Action = VehicleAuthority::Action;

static void TestReplicaParts() {
    gciv::policy::ReplicaParts parts;
    unsigned reads = 0;
    bool flat = false;
    const auto check = [&](unsigned wheel) {
        ++reads;
        return flat && wheel == 4u;
    };
    // One broken door and one rear tyre. Preserve the door event while
    // checking for physical tyre drift without refreshing every frame.
    assert(parts.Observe(1000, 0x14, check) == 0);
    assert(reads == gciv::policy::VehicleDamageMask::kTyres);
    flat = true;
    assert(parts.Observe(1450, 0x14, check) == 0x14);
    assert(reads == gciv::policy::VehicleDamageMask::kTyres);
    flat = false;
    assert(parts.Observe(1500, 0x14, check) == 0x10);
    assert(reads == 2 * gciv::policy::VehicleDamageMask::kTyres);
    parts = {};
    assert(parts.Observe(1510, 0x14, check) == 0);
    flat = true;
    assert(parts.Observe(1550, 0, check) == 0x14);
    assert(parts.Observe(2050, 0, check) == 0x04);
    parts.lastCheckMs = 0xffffff00u;
    assert(parts.Observe(300, 0, check) == 0x04);
}

int main() {
    TestReplicaParts();
    const auto full = VehicleAuthority::EncodeBody(1000);
    assert(VehicleAuthority::FullRepair(1000, 1000, 0x10, 0, full));
    assert(VehicleAuthority::FullRepair(700, 1000, 0, 0, 0));
    assert(!VehicleAuthority::FullRepair(1000, 1000, 0, 0, full));
    assert(!VehicleAuthority::FullRepair(1000, 1000, 0x10, 0, 0));
    assert(!VehicleAuthority::FullRepair(1000, 1000, 0x10, 0x01, full));
    assert(!VehicleAuthority::FullRepair(1000, 1000, 0x10, 0, full | gciv::VF_ON_FIRE));
    assert(!VehicleAuthority::FullRepair(1000, 1000, 0x10, 0, VehicleAuthority::EncodeBody(800)));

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
    assert(ride.IsPlaybackEcho(1, 1, 2, 50));
    assert(!ride.IsPlaybackEcho(1, 1, 2, 200)); // driver stopped sending
    assert(!ride.IsPlaybackEcho(1, 1, 1, 10));  // Host took the wheel
    assert(!ride.IsPlaybackEcho(3, 1, 3, 10));  // new Partner driver
    assert(!ride.IsPlaybackEcho(2, 1, 2, 10));  // same Partner driver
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
    assert(VehicleAuthority::SetEngine(909, 889));
    assert(!VehicleAuthority::SetEngine(999.5f, 1000));
    const auto damaged = VehicleAuthority::EncodeBody(855) | gciv::VF_ENGINE_ON;
    assert(VehicleAuthority::CorrectBody(1000, damaged));
    assert(VehicleAuthority::DecodeBody(damaged) == 855);
    assert(!VehicleAuthority::CorrectBody(855, damaged));
    assert(!VehicleAuthority::CorrectBody(855, gciv::VF_ENGINE_ON));
    assert(!VehicleAuthority::CorrectBody(855, damaged | gciv::VF_DEAD));
    assert(!VehicleAuthority::CorrectBody(2000, damaged));
    assert(!VehicleAuthority::CorrectBody(0, damaged));
    assert(!VehicleAuthority::EncodeBody(0));
    VehicleAuthority::Dents dents;
    assert(dents.Step(1000, false, 100) && dents.allowed == 0 && !dents.Step(1000, false, 200)); // told once
    assert(dents.Step(950, false, 5000) && dents.allowed == 1);                                  // the real car crashes
    assert(!dents.Step(950, false, 6000) && dents.Step(950, false, 7000) && dents.allowed == 0);
    assert(dents.Step(950, true, 8000) && dents.allowed == 1);                                   // driven from here
    assert(dents.Step(1000, false, 9000) && dents.allowed == 0 && dents.Step(990, false, 9100)); // repaired, hit again
    assert(!VehicleAuthority::EncodeBody(1001));
    assert(VehicleAuthority::DecodeBody(0x3ff) == 0);
    for (unsigned hp = 1; hp <= 1000; ++hp) {
        auto bits = VehicleAuthority::EncodeBody(hp);
        assert(!(bits & 0x3ff));
        auto replica = VehicleAuthority::DecodeBody(bits | 0x3ff);
        assert(replica && replica <= 1000 && std::abs(int(replica) - int(hp)) <= 8);
        assert(VehicleAuthority::EncodeBody(replica) == bits);
    }

    assert(VehicleAuthority::ForwardSpeed(0, 0, 0, 1, 0, -8) == -8);
    assert(VehicleAuthority::ForwardSpeed(0, 0, 0, 1, 8, 0) == 0);
    assert(VehicleAuthority::ForwardSpeed(0, 0, 1, 0, 0, -8) == 8);
    assert(VehicleAuthority::ForwardSpeed(0, 0, 0, 1, 0, 80) == 55);
}
