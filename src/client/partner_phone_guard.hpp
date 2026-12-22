#pragma once

#include "iv_natives.hpp"
#include "script_native_hook.hpp"
#include "../shared/sync_policies.hpp"

namespace gciv {

// The Partner's own save keeps running its story, so its contacts call him while he plays the Host's
// story: the phone comes up with Answer/Ignore and covers the relayed dialogue. Such a call is ended
// as it starts to ring. Outgoing calls and the Host's relayed calls never ring and are untouched.
class PartnerPhoneGuard {
public:
    static PartnerPhoneGuard& Instance() {
        static PartnerPhoneGuard guard;
        return guard;
    }

    void Install() {
        native_hook::Install(ring_[0], 0x372C0DF1u, &OnRing<0>);   // START_MOBILE_PHONE_RINGING
        native_hook::Install(ring_[1], 0x59406EB1u, &OnRing<1>);   // START_CUSTOM_MOBILE_PHONE_RINGING
    }

    void Uninstall() {
        for (auto& hook : ring_) {
            if (hook.stub) InterlockedExchange(reinterpret_cast<volatile LONG*>(&hook.stub->detourFn), 0);
        }
        endCall_ = false;
    }

    void SetAuthority(bool connected, bool isHost) {
        block_ = policy::ShouldBlockLocalMissionStart(connected, isHost, true);
        if (!block_) endCall_ = false;
    }

    // Gameplay tick only (inside the crash guard, never while loading).
    void Tick() {
        if (!endCall_) return;
        endCall_ = false;
        // The call script is ended from the game tick, not from inside its own native call.
        iv::TerminateAllScriptsWithThisName(kCallScript);
        iv::StopMobilePhoneRinging();
        iv::DestroyMobilePhone();
        GCIV_LOG("PartnerPhoneGuard: ended a story call from the local save");
    }

private:
    static constexpr const char* kCallScript = "spcellphonecalling";

    template <int I>
    static void __cdecl OnRing(NativeContext* ctx) {
        auto& self = Instance();
        // Only the known call script: anything else that rings could not be ended cleanly.
        if (self.block_ && iv::GetNumberOfInstancesOfStreamedScript(kCallScript) > 0) {
            self.endCall_ = true;
            return;
        }
        if (self.ring_[I].orig) self.ring_[I].orig(ctx);
    }

    native_hook::HookSlot ring_[2]{};
    bool block_ = false;
    bool endCall_ = false;
};

} // namespace gciv
