#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "script_native_hook.hpp"

#include <cstring>
#include <functional>

namespace gciv {

// Tells the Partner how the Host's mission ended. The game's result screen (and the arrest or death
// before it) only plays on the Host; the Partner was just back in free roam without a word.
class MissionResultSync {
public:
    static constexpr const char* kPrefix = "@SYS:MRES:";

    static MissionResultSync& Instance() {
        static MissionResultSync sync;
        return sync;
    }

    void Install() {
        native_hook::Install(hooks_[0], 0x437D3E19u, &OnResult<0>);   // PLAYSTATS_MISSION_PASSED
        native_hook::Install(hooks_[1], 0x50BB02F7u, &OnResult<1>);   // PLAYSTATS_MISSION_FAILED
    }

    void Uninstall() {
        for (auto& hook : hooks_) {
            if (hook.stub) InterlockedExchange(reinterpret_cast<volatile LONG*>(&hook.stub->detourFn), 0);
        }
        pending_ = 0;
    }

    void Tick(NetClient& net, bool isHost) {
        const char result = pending_;
        if (!result) return;
        pending_ = 0;
        if (!isHost || !net.IsConnected()) return;
        CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        std::snprintf(cmd.text, sizeof(cmd.text), "%s%c", kPrefix, result);
        net.SendReliable(MsgType::CoopCmd, cmd);
        GCIV_LOG("MissionResult: %s -> Partner", result == 'P' ? "passed" : "failed");
    }

    // True when the message was a mission result (from the Host, for a Partner).
    static bool Apply(const CoopCmdPayload& cmd, bool fromHost, const std::function<void(const char*)>& toast) {
        if (std::strncmp(cmd.text, kPrefix, std::strlen(kPrefix)) != 0) return false;
        if (fromHost) toast(cmd.text[std::strlen(kPrefix)] == 'P' ? "Mission passed!" : "Mission failed.");
        return true;
    }

private:
    template <int I>
    static void __cdecl OnResult(NativeContext* ctx) {
        Instance().pending_ = I == 0 ? 'P' : 'F';
        if (Instance().hooks_[I].orig) Instance().hooks_[I].orig(ctx);
    }

    native_hook::HookSlot hooks_[2]{};
    char pending_ = 0;
};

} // namespace gciv
