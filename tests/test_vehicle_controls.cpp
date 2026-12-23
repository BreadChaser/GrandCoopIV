#include "../src/shared/sync_policies.hpp"
#include "../src/shared/vehicle_authority_policy.hpp"
#include "../src/shared/vehicle_controls_policy.hpp"

#include <cassert>
#include <cstdio>
#include <limits>

using Controls = gciv::policy::VehicleControls;
using Layout = gciv::policy::VehicleControlsLayout;
using Mask = gciv::policy::VehicleDamageMask;

int main() {
    // The function as it is in 1.2.0.59.
    uint8_t code[] = {0xFF, 0x74, 0x24, 0x04, 0x8B, 0x0D, 0xA4, 0x22, 0x2E, 0x01, 0xE8, 0x61, 0xD0, 0x8C, 0xFF, 0xF3,
                      0x0F, 0x10, 0x44, 0x24, 0x08, 0xF3, 0x0F, 0x11, 0x80, 0x84, 0x10, 0x00, 0x00, 0xC3, 0xCC, 0xCC};
    assert(Layout::Confirmed(code, sizeof(code)) && !Layout::Confirmed(code, 29)); // cut off
    code[25] = 0x94;                                                               // another layout
    assert(!Layout::Confirmed(code, sizeof(code)));

    Controls c;
    c.steer = std::numeric_limits<float>::quiet_NaN();
    assert(!c.Sane());
    c.steer = 0;
    c.gas = 1e9f;
    assert(!c.Sane());

    // Every pedal position next to every angle; the angle stays right for a client that knows only that.
    for (int a = -61; a <= 61; ++a) {
        for (int g = -7; g <= 7; ++g) {
            for (int b = 0; b <= 15; ++b) {
                Controls in;
                in.steer = static_cast<float>(a) / 100.0f;
                in.gas = static_cast<float>(g) / 7.0f;
                in.brake = static_cast<float>(b) / 15.0f;
                const float wire = gciv::policy::WireSanitizer::SanitizeFinite(in.Pack(), 0.0f, -1.0f, 1.0f);
                assert(std::fabs(wire - in.steer) < 0.0001f);
                Controls out;
                out.UnpackPedals(wire);
                assert(std::fabs(out.gas - in.gas) < 0.001f && std::fabs(out.brake - in.brake) < 0.001f);
            }
        }
    }

    for (const float full : {1.0f, -1.0f, 2.5f, 0.0f, -0.0f}) { // a boat's rudder; the receiver's clamp ate the pedals
        Controls in, out;
        in.steer = full;
        in.brake = 1.0f;
        out.UnpackPedals(gciv::policy::WireSanitizer::SanitizeFinite(in.Pack(), 0.0f, -1.0f, 1.0f));
        assert(out.gas == 0.0f && out.brake == 1.0f);
    }

    // An older client sends no pedals. A standing copy lit its lamps for good, a rolling one slid on locked wheels.
    assert(!Mask::HasPedals(4) && !Mask::HasPedals(16) && Mask::HasPedals(Mask::PackSeats(4, 0, true)));
    assert(!Controls::Guess(false, 0).Lit() && Controls::Guess(false, 0).brake > 0 && Controls::Guess(false, 0).handbrake);
    assert(Controls::Guess(true, 0).Lit() && Controls::Guess(true, 20).Lit());
    assert(Controls::Guess(false, 5).brake == 0.0f && !Controls::Guess(false, 5).handbrake);

    // All six tyres of a truck, without touching the seats, the doors or the pedals.
    for (int i = 0; i < Mask::kTyres; ++i) {
        const uint16_t bits = Mask::kTyreBits[i];
        const uint8_t reserved = Mask::Pack(static_cast<uint8_t>(bits), 0x5u);
        const int8_t seats = Mask::PackSeats(16, bits, i % 2 != 0);
        assert((seats & 31) == 16 && Mask::HasPedals(seats) == (i % 2 != 0));
        const uint16_t mask = Mask::Unpack(reserved, seats);
        for (int k = 0; k < Mask::kTyres; ++k) assert(Mask::IsTyreBurst(mask, k) == (k == i));
        assert(Mask::DoorBits(mask) == 0x5u);
        gciv::policy::ReplicaParts parts;
        assert(parts.Observe(1000, mask, [&](uint32_t wheel) { return wheel == Mask::kWheelIndices[i]; }) == bits);
    }
    assert(Mask::Unpack(0, 4) == 0); // an older client: seats only
    std::puts("vehicle controls: OK");
}
