#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace gciv::policy {

// What the driver does with a vehicle: steering angle (radians, left positive), pedals and handbrake. The game
// turns, spins, locks and lights everything else from these, on the real car and on its copy.
struct VehicleControls {
    static constexpr float kMaxSteer = 1.0f;   // as the wire allows; cars reach 0.61
    static constexpr float kMaxPacked = 0.999f; // with the pedals added still below that: a receiver clamps
    static constexpr float kLampPedal = 0.1f;  // the game lights the brake lamps above this
    static constexpr float kRollingSpeed = 0.35f;
    static constexpr uint8_t kHandbrake = 0x80;

    float steer = 0, gas = 0, brake = 0; // gas is negative in reverse
    bool handbrake = false;

    bool Lit() const { return brake > kLampPedal; }

    bool Sane() const {
        return std::isfinite(steer) && std::fabs(steer) < 3.2f && std::isfinite(gas) && std::fabs(gas) < 10.0f &&
               std::isfinite(brake) && std::fabs(brake) < 10.0f;
    }

    // The pedals travel in the lowest eight bits of the angle, far below anything visible: an older client just
    // reads the angle. VehicleDamageMask::kPedals tells that they are there.
    float Pack() const {
        const int g = 8 + static_cast<int>(std::lround(std::clamp(gas, -1.0f, 1.0f) * 7.0f));
        const int b = static_cast<int>(std::lround(std::clamp(brake, 0.0f, 1.0f) * 15.0f));
        const float angle = std::clamp(steer, -kMaxPacked, kMaxPacked);
        uint32_t bits = 0;
        std::memcpy(&bits, &angle, sizeof(bits));
        bits = (bits & ~0xFFu) | static_cast<uint32_t>(g << 4 | b);
        float out = 0;
        std::memcpy(&out, &bits, sizeof(out));
        return out;
    }

    void UnpackPedals(float packed) {
        uint32_t bits = 0;
        std::memcpy(&bits, &packed, sizeof(bits));
        gas = static_cast<float>(static_cast<int>(bits >> 4 & 15u) - 8) / 7.0f;
        gas = std::clamp(gas, -1.0f, 1.0f);
        brake = static_cast<float>(bits & 15u) / 15.0f;
    }

    // From an older client: only the lamps are known. The copy gets its speed from us and needs no braking.
    static VehicleControls Guess(bool lampsLit, float speed) {
        VehicleControls c;
        c.handbrake = speed < kRollingSpeed;
        c.brake = lampsLit ? 0.11f : c.handbrake ? 0.09f : 0.0f;
        return c;
    }
};

// Where they are in the vehicle, for the one layout that the game's own SET_VEHICLE_STEER_BIAS confirms.
struct VehicleControlsLayout {
    static constexpr uint32_t kSteerBias = 0x1084u;
    static constexpr size_t kSteer = 0x1088u, kGas = 0x1078u, kBrake = 0x107Cu, kFlags = 0xF14u, kEnd = 0x108Cu;
    // Index of the online player who controls the vehicle, 0xFF: nobody. For any but the local player the game
    // leaves the controls alone. Otherwise it brakes a car whose driver has no task, or that has none: copies
    // slid along on locked, smoking wheels.
    static constexpr size_t kOwner = 0xF10u;
    static constexpr size_t kWheels = 0xF80u, kWheelCount = 0xF84u; // array of wheels and its length
    static constexpr size_t kWheelSize = 0x170u, kWheelSpin = 0x80u;
    static constexpr uint32_t kMaxWheels = 10u;
    static constexpr uint8_t kNobody = 0xFFu, kSomeoneElse = 5u;

    // code: the function behind the native. "movss [eax+bias], xmm0; ret" ends it.
    static bool Confirmed(const uint8_t* code, size_t size) {
        static constexpr uint8_t store[] = {0xF3, 0x0F, 0x11, 0x80, kSteerBias & 0xFFu, kSteerBias >> 8, 0, 0, 0xC3};
        for (size_t i = 0; i + sizeof(store) <= size; ++i) {
            if (std::memcmp(code + i, store, sizeof(store)) == 0) return true;
        }
        return false;
    }
};

} // namespace gciv::policy
