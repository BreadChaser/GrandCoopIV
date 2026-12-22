#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "script_native_hook.hpp"
#include "script_text.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

namespace gciv {

// Doors of the garages a mission uses: the Host's open for his car, the Partner's stayed shut in front of him.
// The Host learns the names from the scripts, watches the doors and says "GAR:name:1" (open) or ":0".
class GarageSync {
public:
    static GarageSync& Instance() {
        static GarageSync sync;
        return sync;
    }

    void Install() {
        native_hook::Install(hooks_[0], 0x5086785Fu, &OnName<0>); // OPEN_GARAGE
        native_hook::Install(hooks_[1], 0x5C083072u, &OnName<1>); // CLOSE_GARAGE
        native_hook::Install(hooks_[2], 0x6EF667A4u, &OnName<2>); // SET_TARGET_CAR_FOR_MISSION_GARAGE
        native_hook::Install(hooks_[3], 0x6E0A438Au, &OnName<3>); // CHANGE_GARAGE_TYPE
        native_hook::Install(hooks_[4], 0x005868E2u, &OnName<4>); // IS_CAR_IN_GARAGE_AREA
    }

    void Uninstall() {
        for (auto& hook : hooks_) {
            if (hook.stub) InterlockedExchange(reinterpret_cast<volatile LONG*>(&hook.stub->detourFn), 0);
        }
    }

    void TickHost(uint32_t nowMs, NetClient& net) {
        if (nowMs - lastMs_ < 250u) return;
        lastMs_ = nowMs;
        const bool again = nowMs - againMs_ >= 10000u; // for a Partner who joined or reloaded meanwhile
        if (again) againMs_ = nowMs;
        for (auto& kv : doors_) {
            const int open = iv::Call<bool>(0x26BC1939u, const_cast<char*>(kv.first.c_str())) ? 0 : 1; // IS_GARAGE_CLOSED
            if (open == kv.second && !(again && open)) continue;
            kv.second = open;
            CoopCmdPayload cmd{};
            cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
            std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:GAR:%s:%d", kv.first.c_str(), open);
            net.SendReliable(MsgType::CoopCmd, cmd);
        }
    }

    // Partner. True: text was ours.
    bool OnMessage(const char* text) {
        char name[32] = {};
        int open = 0;
        if (std::strncmp(text, "GAR:", 4) != 0) return false;
        if (std::sscanf(text + 4, "%31[A-Za-z0-9_]:%d", name, &open) != 2) return true;
        iv::Call<void>(open ? 0x5086785Fu : 0x5C083072u, name);
        GCIV_LOG("Garage: '%s' %s", name, open ? "opens" : "shuts");
        return true;
    }

    void Reset() { doors_.clear(); }

private:
    template<size_t I>
    static void __cdecl OnName(NativeContext* ctx) {
        auto& self = Instance();
        if (ctx && ctx->m_pArgs && ctx->m_nArgCount >= 1) {
            const char* arg = nullptr;
            std::memcpy(&arg, ctx->m_pArgs, sizeof(arg));
            char name[32];
            CopySafeStr(name, sizeof(name), arg);
            if (name[0] && std::strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") == std::strlen(name) &&
                self.doors_.size() < 16u && self.doors_.emplace(name, 0).second) {
                GCIV_LOG("Garage: a script uses '%s'", name);
            }
        }
        if (self.hooks_[I].orig) self.hooks_[I].orig(ctx);
    }

    std::array<native_hook::HookSlot, 5> hooks_{};
    std::map<std::string, int> doors_; // name -> what the Partner was told
    uint32_t lastMs_ = 0, againMs_ = 0;
};

} // namespace gciv
