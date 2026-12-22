#pragma once

#ifdef GCIV_PLAYTEST

#include "iv_natives.hpp"
#include "script_native_hook.hpp"

#include <cctype>
#include <cstring>
#include <string>
#include <unordered_set>

namespace gciv {

// Playtest only. START_NEW_SCRIPT needs a running script thread (it reads the current thread and
// faults from our game-tick hook), so the start is queued and done inside the next WAIT call any
// game script makes, where the game has set its current thread.
class PlaytestScriptLaunch {
public:
    static PlaytestScriptLaunch& Instance() {
        static PlaytestScriptLaunch launch;
        return launch;
    }

    void Install() {
        const auto exe = IVHooks::Instance().GetExeBase();
        if (!exe) return;
        currentThread_ = reinterpret_cast<const uintptr_t*>(exe + 0x17B54DCu);
        stacks_ = reinterpret_cast<const StackSlot* const*>(exe + 0x174AF14u);   // CE 1.2.0.59
        stackCount_ = reinterpret_cast<const uint16_t*>(exe + 0x174AF18u);
        native_hook::Install(wait_, 0x266716ACu, &Wait);
        native_hook::Install(result_[0], 0x437D3E19u, &OnResult<0>);   // PLAYSTATS_MISSION_PASSED
        native_hook::Install(result_[1], 0x50BB02F7u, &OnResult<1>);   // PLAYSTATS_MISSION_FAILED
        native_hook::Install(result_[2], 0x5FBE5F52u, &OnResult<2>);   // REGISTER_MISSION_PASSED
    }

    void Uninstall() {
        if (wait_.stub) InterlockedExchange(reinterpret_cast<volatile LONG*>(&wait_.stub->detourFn), 0);
        for (auto& hook : result_) {
            if (hook.stub) InterlockedExchange(reinterpret_cast<volatile LONG*>(&hook.stub->detourFn), 0);
        }
        pending_.clear();
    }

    bool Ready() const { return wait_.stub != nullptr; }
    void Queue(const std::string& name) { pending_ = name; }
    bool Pending() const { return !pending_.empty(); }

private:
    // The game's own verdict on a mission.
    template <int I>
    static void __cdecl OnResult(NativeContext* ctx) {
        static constexpr const char* kNames[] = {"PASSED", "FAILED", "PASSED (registered)"};
        GCIV_LOG("Playtest: mission %s", kNames[I]);
        if (Instance().result_[I].orig) Instance().result_[I].orig(ctx);
    }

    static void __cdecl Wait(NativeContext* ctx) {
        auto& self = Instance();
        self.LogNewThread();
        if (!self.pending_.empty() && self.currentThread_ && *self.currentThread_) {
            const std::string name = self.pending_;
            self.pending_.clear();
            // The game hands out fixed-size stacks and returns no thread (then faults) when no free
            // stack has exactly the requested size: use the largest free one.
            const int32_t stack = self.LargestFreeStack();
            if (stack > 0) {
                const int32_t id = iv::StartNewScript(name.c_str(), stack);
                GCIV_LOG("Playtest: started script %s (thread %d, stack %d)", name.c_str(), id, stack);
            } else {
                GCIV_LOG("Playtest: no free script stack for %s", name.c_str());
            }
            iv::MarkScriptAsNoLongerNeeded(name.c_str());
        }
        if (self.wait_.orig) self.wait_.orig(ctx);
    }

    // Names every script as it first waits: shows what the game started on each client.
    void LogNewThread() {
        const uintptr_t thread = currentThread_ ? *currentThread_ : 0;
        if (!thread) return;
        const uint32_t id = *reinterpret_cast<const uint32_t*>(thread + 4u);
        if (!seen_.insert(id).second) return;
        char name[24]{};
        for (uint32_t at = 0x40u; at < 0xC0u && !name[0]; at += 4u) {
            const char* text = reinterpret_cast<const char*>(thread + at);
            size_t n = 0;
            while (n < sizeof(name) - 1 && (std::isalnum(static_cast<unsigned char>(text[n])) || text[n] == '_')) ++n;
            if (n >= 4 && text[n] == '\0') std::memcpy(name, text, n);
        }
        GCIV_LOG("Playtest: script thread %u runs %s (0x%08X)", id, name[0] ? name : "?",
                 *reinterpret_cast<const uint32_t*>(thread + 8u));
    }

    struct StackSlot { uint32_t owner; int32_t size; uint32_t memory; };

    int32_t LargestFreeStack() const {
        if (!stacks_ || !*stacks_ || !stackCount_) return 0;
        int32_t best = 0;
        for (uint16_t i = 0; i < *stackCount_ && i < 256; ++i) {
            const StackSlot& slot = (*stacks_)[i];
            if (slot.owner == 0 && slot.size > best) best = slot.size;
        }
        return best;
    }

    native_hook::HookSlot wait_{};
    native_hook::HookSlot result_[3]{};
    const StackSlot* const* stacks_ = nullptr;
    const uint16_t* stackCount_ = nullptr;
    const uintptr_t* currentThread_ = nullptr;
    std::string pending_;
    std::unordered_set<uint32_t> seen_;
};

} // namespace gciv

#endif // GCIV_PLAYTEST
