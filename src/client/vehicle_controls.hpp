#pragma once

#include "ce_player_memory.hpp"
#include "iv_natives.hpp"
#include "../shared/vehicle_controls_policy.hpp"

namespace gciv {

// Steering angle and brake lamps of a vehicle. The game turns each front wheel itself from the angle.
class VehicleControls : private CePlayerMemory {
public:
    static bool Read(iv::Vehicle car, float& steer, bool& lampsLit) {
        uint8_t* at = Address(car);
        if (!at) return false;
        const float angle = Field(at, Layout().steer), pedal = Field(at, Layout().brake);
        if (!policy::VehicleControls::Sane(angle, pedal)) return false;
        steer = policy::VehicleControls::Steer(angle);
        lampsLit = policy::VehicleControls::Lit(pedal);
        return true;
    }

    static bool Show(iv::Vehicle copy, float steer, bool lampsLit) {
        uint8_t* at = Address(copy);
        if (!at) return false;
        Field(at, Layout().steer) = policy::VehicleControls::Steer(steer);
        float& pedal = Field(at, Layout().brake);
        pedal = policy::VehicleControls::CopyPedal(pedal, lampsLit);
        return true;
    }

private:
    static float& Field(uint8_t* vehicle, size_t offset) { return *reinterpret_cast<float*>(vehicle + offset); }

    static uint8_t* Address(iv::Vehicle car) {
        return Layout().Known() ? const_cast<uint8_t*>(IVHooks::Instance().VehicleAddress(car, Layout().steer + 4u)) : nullptr;
    }

    static const policy::VehicleControls& Layout() {
        static const policy::VehicleControls layout = Find();
        return layout;
    }

    // The native's handler only passes its two arguments on.
    static policy::VehicleControls Find() {
        const auto handler = reinterpret_cast<uintptr_t>(IVHooks::Instance().GetNativeHandler(0x091D1480u));
        uint8_t code[48]{};
        policy::VehicleControls found;
        for (uintptr_t i = 0; handler && i < 40u && !found.Known(); ++i) {
            const uintptr_t inner = Target(handler + i);
            if (inner && Read(inner, code)) found = policy::VehicleControls::FromSteerBiasCode(code, sizeof(code));
        }
        GCIV_LOG("VehicleControls: steering %s", found.Known() ? "found" : "NOT found, wheels are estimated");
        return found;
    }

    using CePlayerMemory::Read;
};

} // namespace gciv
