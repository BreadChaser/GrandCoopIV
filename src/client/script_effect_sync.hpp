#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "script_native_hook.hpp"
#include "script_text.hpp"
#include "../shared/script_effect_policy.hpp"

#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gciv {

// Host -> Partner: effects a script starts at a place in the world (ScriptEffect). Those tied to a ped, a car
// or an object are not shared.
class ScriptEffectSync {
public:
    static ScriptEffectSync& Instance() {
        static ScriptEffectSync sync;
        return sync;
    }

    void Install() {
        native_hook::Install(start_, 0x3A774777u, &OnStart);     // START_PTFX
        native_hook::Install(trigger_, 0x21C44026u, &OnTrigger); // TRIGGER_PTFX
        native_hook::Install(stop_, 0x0EAA4429u, &OnStop<0>);    // STOP_PTFX
        native_hook::Install(remove_, 0x4AF643D5u, &OnStop<1>);  // REMOVE_PTFX
    }

    void Uninstall() {
        for (auto* hook : {&start_, &trigger_, &stop_, &remove_}) {
            if (hook->stub) InterlockedExchange(reinterpret_cast<volatile LONG*>(&hook->stub->detourFn), 0);
        }
    }

    void TickHost(NetClient& net) {
        if (!fresh_) { // effects this payload knows nothing of (after a hot reload) could never be stopped
            fresh_ = true;
            nextId_ = GetTickCount() & 0xFFFFu; // not the numbers of the previous one
            queue_.insert(queue_.begin(), Command("FX-:0", {0.0f, 0.0f, 0.0f}));
        }
        for (const auto& c : queue_) net.SendReliable(MsgType::CoopCmd, c);
        queue_.clear();
    }

    // Partner. True: text was ours.
    bool OnMessage(const char* text, float x, float y, float z) {
        if (std::strncmp(text, "FX-:", 4) == 0) {
            unsigned id = 0;
            if (std::sscanf(text + 4, "%X", &id) != 1) return true;
            if (id == 0) StopAll(kResetSparesMs);
            else if (!Stop(id)) { // overtook its start
                if (stopped_.size() >= 64u) stopped_.clear();
                stopped_.insert(id);
            }
            return true;
        }
        if (std::strncmp(text, "FX+:", 4) != 0) return false;
        policy::ScriptEffect fx;
        if (!policy::ScriptEffect::Decode(text, fx) || !policy::WireSanitizer::IsValidWorldPos(x, y, z)) return true;
        if (fx.id != 0 && stopped_.erase(fx.id) != 0) return true;
        if (fx.id != 0) Stop(fx.id);
        const uint32_t handle = iv::Call<uint32_t>(fx.id ? 0x3A774777u : 0x21C44026u, const_cast<char*>(fx.name.c_str()),
                                                   x, y, z, fx.rx, fx.ry, fx.rz, fx.scale);
        if (fx.id != 0 && handle != 0) mine_[fx.id] = {handle, GetTickCount()};
        GCIV_LOG("ScriptEffect: '%s' id %X at (%.0f, %.0f, %.0f) scale %.1f -> %u", fx.name.c_str(), fx.id, x, y, z, fx.scale, handle);
        return true;
    }

    // Partner: the Host is gone or another one took over.
    void Reset() {
        StopAll();
        queue_.clear();
        fresh_ = false;
    }

private:
    static bool ReadArgs(NativeContext* ctx, policy::ScriptEffect& fx, float (&at)[3]) {
        if (!ctx || !ctx->m_pArgs || ctx->m_nArgCount < 8) return false;
        const auto* words = static_cast<const uint32_t*>(static_cast<const void*>(ctx->m_pArgs));
        const char* name = reinterpret_cast<const char*>(static_cast<uintptr_t>(words[0]));
        char text[policy::ScriptEffect::kMaxName + 2];
        CopySafeStr(text, sizeof(text), name);
        float f[7];
        std::memcpy(f, words + 1, sizeof(f));
        fx.name = text;
        std::memcpy(at, f, sizeof(at));
        fx.rx = f[3]; fx.ry = f[4]; fx.rz = f[5]; fx.scale = f[6];
        return policy::ScriptEffect::ValidName(fx.name) && fx.scale > 0.0f && fx.scale <= 20.0f;
    }

    void Queue(const std::string& text, const float (&at)[3]) {
        if (queue_.size() < 32u) queue_.push_back(Command(text, at));
    }

    static CoopCmdPayload Command(const std::string& text, const float (&at)[3]) {
        CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        cmd.x = at[0]; cmd.y = at[1]; cmd.z = at[2];
        std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:%s", text.c_str());
        return cmd;
    }

    static void __cdecl OnStart(NativeContext* ctx) { Started(ctx, Instance().start_, true); }
    static void __cdecl OnTrigger(NativeContext* ctx) { Started(ctx, Instance().trigger_, false); }

    static void Started(NativeContext* ctx, const native_hook::HookSlot& hook, bool lasting) {
        auto& self = Instance();
        policy::ScriptEffect fx;
        float at[3]{};
        const bool ok = ReadArgs(ctx, fx, at); // before the call: the result may overwrite the arguments
        if (hook.orig) hook.orig(ctx);
#ifdef GCIV_PLAYTEST
        GCIV_LOG("ScriptEffect: script %s '%s' at (%.0f, %.0f, %.0f) rot %.0f %.0f %.0f scale %.2f args %u ok %d", lasting ? "starts" : "triggers",
                 fx.name.c_str(), at[0], at[1], at[2], fx.rx, fx.ry, fx.rz, fx.scale, ctx ? static_cast<unsigned>(ctx->m_nArgCount) : 0u, ok ? 1 : 0);
#endif
        if (!ok) return;
        if (lasting) {
            const uint32_t handle = ctx->m_pReturn ? *static_cast<const uint32_t*>(static_cast<const void*>(ctx->m_pReturn)) : 0u;
            if (handle == 0) return;
            if (self.ids_.size() > 256u) self.ids_.clear();
            fx.id = self.ids_[handle] = self.nextId_ = self.nextId_ % 0xFFFFu + 1u;
        }
        self.Queue(fx.Encode(), at);
    }

    template<int Which>
    static void __cdecl OnStop(NativeContext* ctx) {
        auto& self = Instance();
        if (ctx && ctx->m_pArgs && ctx->m_nArgCount >= 1) {
            uint32_t handle = 0;
            std::memcpy(&handle, ctx->m_pArgs, sizeof(handle));
            const auto it = self.ids_.find(handle);
            if (it != self.ids_.end()) {
                char text[16];
                std::snprintf(text, sizeof(text), "FX-:%X", static_cast<unsigned>(it->second));
                self.ids_.erase(it);
                self.Queue(text, {0.0f, 0.0f, 0.0f});
            }
        }
        const auto& hook = Which == 0 ? self.stop_ : self.remove_;
        if (hook.orig) hook.orig(ctx);
    }

    bool Stop(uint32_t id) {
        const auto it = mine_.find(id);
        if (it == mine_.end()) return false;
        iv::Call<void>(0x0EAA4429u, it->second.handle);
        mine_.erase(it);
        return true;
    }

    // spareMs: a reset can arrive after the first effects of the reloaded Host; those are younger than his reload.
    static constexpr uint32_t kResetSparesMs = 1500;
    void StopAll(uint32_t spareMs = 0) {
        for (auto it = mine_.begin(); it != mine_.end();) {
            if (spareMs != 0 && GetTickCount() - it->second.sinceMs < spareMs) { ++it; continue; }
            iv::Call<void>(0x4AF643D5u, it->second.handle);
            it = mine_.erase(it);
        }
        stopped_.clear();
    }

    native_hook::HookSlot start_{}, trigger_{}, stop_{}, remove_{};
    std::vector<CoopCmdPayload> queue_;
    std::unordered_map<uint32_t, uint32_t> ids_;  // Host: effect -> number for the wire
    struct Mine { uint32_t handle, sinceMs; };
    std::unordered_map<uint32_t, Mine> mine_;     // Partner: that number -> own effect
    std::unordered_set<uint32_t> stopped_;        // Partner: stops that came before their start
    uint32_t nextId_ = 0;
    bool fresh_ = false;
};

} // namespace gciv
