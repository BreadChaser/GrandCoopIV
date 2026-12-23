#pragma once

#include "ce_player_memory.hpp"
#include "iv_natives.hpp"
#include "../shared/vehicle_controls_policy.hpp"

#include <vector>

namespace gciv {

// Reads the driver's controls of a real vehicle and holds a copy to them.
class VehicleControls : private CePlayerMemory {
    using Layout = policy::VehicleControlsLayout;

public:
    static bool Read(iv::Vehicle car, policy::VehicleControls& out) {
        const uint8_t* at = Address(car);
        if (!at) return false;
        policy::VehicleControls c;
        std::memcpy(&c.steer, at + Layout::kSteer, sizeof(float));
        std::memcpy(&c.gas, at + Layout::kGas, sizeof(float));
        std::memcpy(&c.brake, at + Layout::kBrake, sizeof(float));
        c.handbrake = (at[Layout::kFlags] & policy::VehicleControls::kHandbrake) != 0;
        if (!c.Sane()) return false;
        out = c;
        return true;
    }

    // Holds until the next Release().
    static bool Show(iv::Vehicle copy, const policy::VehicleControls& c) {
        uint8_t* at = Address(copy);
        if (!at) return false;
        const float steer = std::clamp(c.steer, -c.kMaxSteer, c.kMaxSteer);
        std::memcpy(at + Layout::kSteer, &steer, sizeof(float));
        std::memcpy(at + Layout::kGas, &c.gas, sizeof(float));
        std::memcpy(at + Layout::kBrake, &c.brake, sizeof(float));
        uint8_t& flags = at[Layout::kFlags];
        flags = static_cast<uint8_t>(c.handbrake ? flags | c.kHandbrake : flags & ~c.kHandbrake);
        if (at[Layout::kOwner] == Layout::kNobody) {
            at[Layout::kOwner] = Layout::kSomeoneElse;
            Held().push_back(copy);
        }
        return true;
    }

    // A boat has none, and the game then calls it "on all wheels".
    static bool HasWheels(iv::Vehicle car) {
        const uint8_t* at = Address(car);
        uint32_t count = 1;
        if (at) std::memcpy(&count, at + Layout::kWheelCount, sizeof(count));
        return count != 0;
    }

    // The game stops the wheels of a vehicle that is put somewhere, even a centimetre further: while this
    // lives, they keep turning.
    class KeepSpinning {
    public:
        explicit KeepSpinning(iv::Vehicle car) : car_(car) { Each([](float& kept, float& spin) { kept = spin; }); }
        ~KeepSpinning() { Each([](float& kept, float& spin) { if (spin == 0.0f) spin = kept; }); }
        KeepSpinning(const KeepSpinning&) = delete;
        KeepSpinning& operator=(const KeepSpinning&) = delete;

    private:
        template <typename Do>
        void Each(Do act) {
            uint8_t* at = Address(car_);
            if (!at) return;
            uint8_t* wheels = nullptr;
            uint32_t count = 0;
            std::memcpy(&wheels, at + Layout::kWheels, sizeof(wheels));
            std::memcpy(&count, at + Layout::kWheelCount, sizeof(count));
            if (reinterpret_cast<uintptr_t>(wheels) < 0x10000u || count > Layout::kMaxWheels) return;
            for (uint32_t i = 0; i < count; ++i) {
                act(spin_[i], *reinterpret_cast<float*>(wheels + i * Layout::kWheelSize + Layout::kWheelSpin));
            }
        }
        iv::Vehicle car_;
        float spin_[Layout::kMaxWheels]{};
    };

    // Start of every tick and before unloading: a vehicle that is no longer played as a copy, because it was
    // left alone or a player here took it, is the game's again.
    static void Release() {
        for (const iv::Vehicle car : Held()) {
            uint8_t* at = Address(car);
            if (at && at[Layout::kOwner] == Layout::kSomeoneElse) at[Layout::kOwner] = Layout::kNobody;
        }
        Held().clear();
    }

private:
    static std::vector<iv::Vehicle>& Held() {
        static std::vector<iv::Vehicle> held;
        return held;
    }

    static uint8_t* Address(iv::Vehicle car) {
        static const bool known = Known();
        return known ? const_cast<uint8_t*>(IVHooks::Instance().VehicleAddress(car, Layout::kEnd)) : nullptr;
    }

    // The native's handler only passes its two arguments on.
    static bool Known() {
        const auto handler = reinterpret_cast<uintptr_t>(IVHooks::Instance().GetNativeHandler(0x091D1480u));
        uint8_t code[48]{};
        bool found = false;
        for (uintptr_t i = 0; handler && i < 40u && !found; ++i) {
            const uintptr_t inner = Target(handler + i);
            found = inner && CePlayerMemory::Read(inner, code) && Layout::Confirmed(code, sizeof(code));
        }
        GCIV_LOG("VehicleControls: %s", found ? "found" : "NOT found, wheels are estimated");
        return found;
    }
};

} // namespace gciv
