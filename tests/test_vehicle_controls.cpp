#include "../src/shared/sync_policies.hpp"
#include "../src/shared/vehicle_authority_policy.hpp"
#include "../src/shared/vehicle_controls_policy.hpp"

#include <cassert>
#include <cstdio>
#include <limits>

using Controls = gciv::policy::VehicleControls;
using Mask = gciv::policy::VehicleDamageMask;

int main() {
    // The function as it is in 1.2.0.59.
    uint8_t code[] = {0xFF, 0x74, 0x24, 0x04, 0x8B, 0x0D, 0xA4, 0x22, 0x2E, 0x01, 0xE8, 0x61, 0xD0, 0x8C, 0xFF, 0xF3,
                      0x0F, 0x10, 0x44, 0x24, 0x08, 0xF3, 0x0F, 0x11, 0x80, 0x84, 0x10, 0x00, 0x00, 0xC3, 0xCC, 0xCC};
    const auto found = Controls::FromSteerBiasCode(code, sizeof(code));
    assert(found.Known() && found.steer == 0x1088 && found.brake == 0x107C);
    assert(!Controls::FromSteerBiasCode(code, 29).Known()); // cut off
    code[26] = 0x90;                                         // an offset no vehicle has
    assert(!Controls::FromSteerBiasCode(code, sizeof(code)).Known());
    code[26] = 0x10;
    code[24] = 0x81;                                         // another register: another function
    assert(!Controls::FromSteerBiasCode(code, sizeof(code)).Known());

    assert(Controls::Steer(0.611f) == 0.611f && Controls::Steer(-3.0f) == -1.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    assert(Controls::Steer(nan) == 0.0f && !Controls::Sane(nan, 0) && !Controls::Sane(0, nan) && !Controls::Sane(1e9f, 0));

    // A standing copy came with 0.2 on the pedal and lit its lamps for good.
    assert(!Controls::Lit(Controls::CopyPedal(0.2f, false)) && Controls::CopyPedal(0.2f, false) > 0);
    assert(Controls::Lit(Controls::CopyPedal(0.0f, true)));
    assert(Controls::CopyPedal(0.0f, false) == 0.0f && Controls::CopyPedal(1.0f, true) == 1.0f);

    // All six tyres of a truck, without touching the seats or the doors.
    for (int i = 0; i < Mask::kTyres; ++i) {
        const uint16_t bits = Mask::kTyreBits[i];
        const uint8_t reserved = Mask::Pack(static_cast<uint8_t>(bits), 0x5u);
        const int8_t seats = Mask::PackSeats(16, bits);
        assert(seats > 0 && (seats & 31) == 16);
        const uint16_t mask = Mask::Unpack(reserved, seats);
        for (int k = 0; k < Mask::kTyres; ++k) assert(Mask::IsTyreBurst(mask, k) == (k == i));
        assert(Mask::DoorBits(mask) == 0x5u);
        gciv::policy::ReplicaParts parts;
        assert(parts.Observe(1000, mask, [&](uint32_t wheel) { return wheel == Mask::kWheelIndices[i]; }) == bits);
    }
    assert(Mask::Unpack(0, 4) == 0); // an older client: seats only
    std::puts("vehicle controls: OK");
}
