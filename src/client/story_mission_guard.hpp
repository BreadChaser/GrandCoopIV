#pragma once

#include "iv_natives.hpp"
#include "script_native_hook.hpp"
#include "../shared/sync_policies.hpp"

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
        auto* native = reinterpret_cast<uint8_t*>(exe + 0x7B1410u);
        // CE 1.2.0.59: CAN_PLAYER_START_MISSION pushes the player index and calls
        // the game check at RVA 0x7B29B0. main.sco can cache the wrapper before
        // the payload loads, so patch its call rather than the native table entry.
        constexpr uint8_t kPrefix[] = {0x56, 0x8B, 0x74, 0x24, 0x08, 0x8B, 0x46, 0x08, 0xFF, 0x30};
        if (std::memcmp(native, kPrefix, sizeof(kPrefix)) != 0) return;
        auto* stub = native_hook::InstallCallSite(native + sizeof(kPrefix), exe + 0x7B29B0u);
        if (!stub) return;

        currentThread_ = reinterpret_cast<const uintptr_t*>(exe + 0x17B54DCu);
        stub_ = stub;
        InterlockedExchange(reinterpret_cast<volatile LONG*>(&stub_->detourFn),
                            reinterpret_cast<LONG>(&CanStartMission));
    }

    void Uninstall() {
        if (stub_) InterlockedExchange(reinterpret_cast<volatile LONG*>(&stub_->detourFn), 0);
    }

    void SetAuthority(bool connected, bool isHost) {
        blockLauncher_ = policy::ShouldBlockLocalMissionStart(connected, isHost, true);
    }

private:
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
    bool blockLauncher_ = false;
};

} // namespace gciv
