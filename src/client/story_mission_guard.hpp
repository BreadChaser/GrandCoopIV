#pragma once

#include "../shared/exe_sites.hpp"
#include "iv_natives.hpp"
#include "script_native_hook.hpp"
#include "../shared/mission_start_guard_policy.hpp"

#include <cstdio>
#include <cstdlib>

namespace gciv {

class StoryMissionGuard {
public:
    static StoryMissionGuard& Instance() {
        static StoryMissionGuard guard;
        return guard;
    }

    void Install() {
        const uintptr_t exe = IVHooks::Instance().GetExeBase();
        if (!exe) return;
        // CAN_PLAYER_START_MISSION pushes the player index and calls the game
        // check. main.sco can cache the wrapper before the payload loads, so
        // patch its call rather than the native table entry.
        constexpr uint8_t kPrefix[] = {0x56, 0x8B, 0x74, 0x24, 0x08, 0x8B, 0x46, 0x08, 0xFF, 0x30};
        native_hook::PersistentHookStub* stub = nullptr;
        exe_sites::FirstAccepted([&](const exe_sites::Build& build) {
            auto* native = reinterpret_cast<uint8_t*>(exe + build.missionNative);
            if (std::memcmp(native, kPrefix, sizeof(kPrefix)) != 0) return false;
            stub = native_hook::InstallCallSite(native + sizeof(kPrefix), exe + build.missionCheck);
            return stub != nullptr;
        });
        if (!stub) {
            GCIV_LOG("StoryMissionGuard: mission start check not found (unknown game build)");
            return;
        }

        currentThread_ = reinterpret_cast<const uintptr_t*>(exe + 0x17B54DCu);
        stub_ = stub;
        char saved[16]{};
        if (GetEnvironmentVariableA(kPartnerSince, saved, sizeof(saved))) {
            policy_.Restore(static_cast<uint32_t>(std::strtoul(saved, nullptr, 10)));
            SetEnvironmentVariableA(kPartnerSince, nullptr);
        }
        SetAuthority(false, false);
        InterlockedExchange(reinterpret_cast<volatile LONG*>(&stub_->detourFn),
                            reinterpret_cast<LONG>(&CanStartMission));
    }

    void Uninstall() {
        if (policy_.partner) { // the next payload takes over (hot reload)
            char saved[16]{};
            std::snprintf(saved, sizeof(saved), "%lu", static_cast<unsigned long>(policy_.partnerMs));
            SetEnvironmentVariableA(kPartnerSince, saved);
        }
        if (stub_) InterlockedExchange(reinterpret_cast<volatile LONG*>(&stub_->detourFn), 0);
    }

    void SetAuthority(bool connected, bool isHost) {
        blockLauncher_ = policy_.Block(GetTickCount(), connected, isHost);
    }

private:
    static constexpr const char* kPartnerSince = "GCIV_PARTNER_SINCE";

    static bool __cdecl CanStartMission(int player) {
        auto& self = Instance();
        if (self.blockLauncher_ && self.IsMissionLauncher()) return false;
        return reinterpret_cast<bool(__cdecl*)(int)>(self.stub_->origHandler)(player);
    }

    bool IsMissionLauncher() const {
        // The active script thread stores its program hash eight bytes from its start.
        const uintptr_t thread = *currentThread_;
        return thread && *reinterpret_cast<const uint32_t*>(thread + 8u) == iv::Joaat("main");
    }

    native_hook::PersistentHookStub* stub_ = nullptr;
    const uintptr_t* currentThread_ = nullptr;
    policy::MissionStartGuard policy_;
    bool blockLauncher_ = false;
};

} // namespace gciv
