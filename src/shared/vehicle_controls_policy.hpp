#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace gciv::policy {

// Where a vehicle keeps its steering angle and brake pedal, read from the game's own SET_VEHICLE_STEER_BIAS:
// the three lie next to each other. The game writes the same two for the cars of other players online.
struct VehicleControls {
    static constexpr float kMaxSteer = 1.0f;      // radians, as the wire allows; cars reach 0.61
    static constexpr float kLampPedal = 0.1f;     // the game lights the brake lamps above this
    static constexpr float kPedalLit = 0.2f, kPedalDark = 0.09f; // on a copy: both still hold it

    size_t steer = 0, brake = 0; // offsets in the vehicle; 0: unknown build, leave them alone

    // code: the function behind the native. "movss [eax+bias], xmm0; ret" ends it.
    static VehicleControls FromSteerBiasCode(const uint8_t* code, size_t size) {
        static constexpr uint8_t store[] = {0xF3, 0x0F, 0x11, 0x80};
        VehicleControls c;
        for (size_t i = 0; i + 9 <= size; ++i) {
            if (std::memcmp(code + i, store, sizeof(store)) != 0 || code[i + 8] != 0xC3) continue;
            uint32_t bias = 0;
            std::memcpy(&bias, code + i + 4, sizeof(bias));
            if (bias < 0x400u || bias > 0x2000u || bias % 4u != 0) return c;
            c.steer = bias + 4u;
            c.brake = bias - 8u;
            return c;
        }
        return c;
    }

    bool Known() const { return steer != 0; }

    static bool Sane(float angle, float pedal) {
        return std::isfinite(angle) && std::fabs(angle) < 3.2f && std::isfinite(pedal) && std::fabs(pedal) < 10.0f;
    }
    static float Steer(float angle) { return std::isfinite(angle) ? std::clamp(angle, -kMaxSteer, kMaxSteer) : 0.0f; }
    static bool Lit(float pedal) { return pedal > kLampPedal; }

    // Pedal for a copy whose lamps must be lit or dark; the one it has when that already fits.
    static float CopyPedal(float now, bool lit) {
        return Lit(now) == lit ? now : lit ? kPedalLit : kPedalDark;
    }
};

} // namespace gciv::policy
