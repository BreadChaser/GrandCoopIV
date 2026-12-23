#pragma once

#include "vehicle_sync_state.hpp"

namespace gciv {

// Called only on a fresh snapshot for a live, non-locally-driven replica.
inline void ApplyReplicaDamage(SyncedVehicleEntry& e, uint32_t nowMs) {
    const uint16_t wanted = policy::VehicleDamageMask::Unpack(e.data.reserved, e.data.seatCount);
    const float hostEh = std::clamp(e.data.engineHealth, -400.0f, 1000.0f);
    if (policy::VehicleAuthority::FullRepair(e.lastAppliedEngineHealth, hostEh,
            e.parts.applied, wanted, e.data.flags)) {
        iv::FixCar(e.handle);
        e.parts = {};
        e.lastKnownHealth         = 1000;
        e.lastBrokenWindowMask    = 0;
    }
    // Playback collisions can stall a replica even when the sender's
    // health never changed. Compare the actual engine on each new sample.
    e.lastAppliedEngineHealth = hostEh;
    const float engine = iv::GetEngineHealth(e.handle);
    if (policy::VehicleAuthority::SetEngine(engine, hostEh)) {
        iv::SetEngineHealth(e.handle, hostEh);
        if (engine <= 0 && hostEh > 0 && (e.data.flags & VF_ENGINE_ON))
            iv::SetCarEngineOn(e.handle, true, true);
    }
    uint32_t hp = 0;
    iv::GetCarHealth(e.handle, &hp);
    if (policy::VehicleAuthority::CorrectBody(hp, e.data.flags)) {
        hp = policy::VehicleAuthority::DecodeBody(e.data.flags);
        iv::SetCarHealth(e.handle, hp);
    }
    // A replicated correction is not damage caused by the local player.
    e.lastKnownHealth = hp;
    const auto actual = e.parts.Observe(nowMs, wanted, [&](uint32_t wheel) {
        return iv::IsCarTyreBurst(e.handle, wheel);
    });
    if (wanted != actual) {
        for (int ti = 0; ti < policy::VehicleDamageMask::kTyres; ++ti) {
            bool wantBurst = policy::VehicleDamageMask::IsTyreBurst(wanted, ti);
            bool hadBurst  = policy::VehicleDamageMask::IsTyreBurst(actual, ti);
            if (wantBurst != hadBurst) {
                uint32_t wheelIdx = policy::VehicleDamageMask::kWheelIndices[ti];
                if (wantBurst) iv::BurstCarTyre(e.handle, wheelIdx);
                else           iv::FixCarTyre(e.handle, wheelIdx);
            }
            bool wantDoorDmg = policy::VehicleDamageMask::IsDoorBroken(wanted, ti);
            bool hadDoorDmg  = policy::VehicleDamageMask::IsDoorBroken(actual, ti);
            if (wantDoorDmg && !hadDoorDmg) {
                iv::BreakCarDoor(e.handle, static_cast<uint32_t>(ti), true);
            }
        }
    }
    // Explicit car fire sync: ignite or extinguish to match owner's VF_ON_FIRE state
    bool wantFire = (e.data.flags & VF_ON_FIRE) != 0;
    bool hasFire  = iv::IsCarOnFire(e.handle);
    if (wantFire && !hasFire) {
        iv::StartCarFire(e.handle);
    } else if (!wantFire && hasFire) {
        iv::ExtinguishCarFire(e.handle);
    }
}

} // namespace gciv
