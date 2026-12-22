#pragma once

#include "iv_natives.hpp"
#include "script_native_hook.hpp"
#include "../shared/mission_blip_policy.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace gciv {

// The marker a script drew the GPS route to. That is the objective, whatever its icon: "Logging On" sends
// the Host to an internet cafe, an icon that otherwise is just scenery and is not shared.
class ScriptRoute {
public:
    static ScriptRoute& Instance() {
        static ScriptRoute route;
        return route;
    }

    void Install() {
        native_hook::Install(hook_, 0x7B8D68E7u, &OnSet); // SET_ROUTE
        char text[16]{};
        if (GetEnvironmentVariableA(kKept, text, sizeof(text)) > 0) {
            routed_.OnSet(static_cast<int32_t>(std::strtol(text, nullptr, 10)), true);
        }
    }

    void Uninstall() {
        if (hook_.stub) InterlockedExchange(reinterpret_cast<volatile LONG*>(&hook_.stub->detourFn), 0);
    }

    // 0: no route.
    iv::Blip Marker() const {
        const iv::Blip b = routed_.Marker();
        return b != 0 && iv::DoesBlipExist(b) && iv::GetBlipInfoIdDisplay(b) != 0 ? b : 0;
    }

private:
    static constexpr const char* kKept = "GCIV_ROUTED_BLIP"; // for the next payload: the script sets it only once

    static void __cdecl OnSet(NativeContext* ctx) {
        auto& self = Instance();
        if (ctx && ctx->m_pArgs && ctx->m_nArgCount >= 2) {
            int32_t args[2];
            std::memcpy(args, ctx->m_pArgs, sizeof(args));
            if (self.routed_.OnSet(args[0], args[1] != 0)) {
                char text[16];
                std::snprintf(text, sizeof(text), "%d", static_cast<int>(self.routed_.Marker()));
                SetEnvironmentVariableA(kKept, text);
            }
        }
        if (self.hook_.orig) self.hook_.orig(ctx);
    }

    native_hook::HookSlot hook_{};
    policy::RoutedMarker routed_;
};

} // namespace gciv
