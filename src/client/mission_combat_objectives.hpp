#pragma once

#include "../shared/mission_combat_objectives.hpp"
#include "iv_natives.hpp"
#include "script_native_hook.hpp"

#include <unordered_map>

namespace gciv {

class MissionCombatObjectives {
public:
    static MissionCombatObjectives& Instance() {
        static MissionCombatObjectives objectives;
        return objectives;
    }

    void Install() {
        const auto exe = IVHooks::Instance().GetExeBase();
        if (!exe) return;
        currentThread_ = reinterpret_cast<const uintptr_t*>(exe + 0x17B54DCu);
        native_hook::Install(vehicleDamage_, 0x61487DBFu, &HasVehicleDamage);
    }

    void Uninstall() {
        if (vehicleDamage_.stub) {
            InterlockedExchange(reinterpret_cast<volatile LONG*>(&vehicleDamage_.stub->detourFn), 0);
        }
    }

    void Reset() { hits_.clear(); }

    void RecordVehicleHit(iv::Vehicle vehicle, uint32_t nowMs) {
        for (auto it = hits_.begin(); it != hits_.end();) {
            if (nowMs - it->second > policy::MissionCombatObjectives::kDamageCreditMs) it = hits_.erase(it);
            else ++it;
        }
        hits_[vehicle] = nowMs ? nowMs : 1u;
    }

private:
    static void __cdecl HasVehicleDamage(NativeContext* ctx) {
        auto& self = Instance();
        if (self.vehicleDamage_.orig) self.vehicleDamage_.orig(ctx);
        if (self.hits_.empty() || !ctx || !ctx->m_pReturn || !ctx->m_pArgs ||
            ctx->m_nArgCount < 2 || !self.currentThread_ || !*self.currentThread_) return;

        auto* result = reinterpret_cast<uint32_t*>(ctx->m_pReturn);
        if (*result) return;
        const uint32_t script = *reinterpret_cast<const uint32_t*>(*self.currentThread_ + 8u);
        const std::string_view mission = script == iv::Joaat("roman7") ? "roman7" :
                                         script == iv::Joaat("vlad3") ? "vlad3" : "";
        if (mission.empty()) return;

        const auto* args = reinterpret_cast<const int32_t*>(ctx->m_pArgs);
        const iv::Vehicle vehicle = args[0];
        const auto hit = self.hits_.find(vehicle);
        if (hit == self.hits_.end()) return;
        const bool vehicleExists = iv::DoesVehicleExist(vehicle);
        if (policy::MissionCombatObjectives::AcceptVehicleHit(
                mission, args[1] == iv::GetLocalPlayerPed(), vehicleExists,
                vehicleExists && iv::IsCarAMissionCar(vehicle), hit->second, GetTickCount())) {
            *result = 1;
            self.hits_.erase(hit);
        }
    }

    native_hook::HookSlot vehicleDamage_{};
    const uintptr_t* currentThread_ = nullptr;
    std::unordered_map<iv::Vehicle, uint32_t> hits_;
};

} // namespace gciv
