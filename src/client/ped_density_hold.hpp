#pragma once

#include "iv_natives.hpp"
#include "script_native_hook.hpp"
#include "../shared/ped_room_policy.hpp"

#include <cstring>

namespace gciv {

// After a jump across town the game refills the streets as fast as PedRoomKeeper clears them, and then
// blocks for seconds while the place's own script creates its people. So no new passers-by for a moment.
// A mission may set its own density meanwhile: that value is noted and put in force afterwards.
class PedDensityHold {
public:
    static PedDensityHold& Instance() {
        static PedDensityHold hold;
        return hold;
    }

    void Install() { native_hook::Install(hook_, 0x540F2DF7u, &OnSet); } // SET_PED_DENSITY_MULTIPLIER

    void Uninstall() {
        if (hook_.stub) InterlockedExchange(reinterpret_cast<volatile LONG*>(&hook_.stub->detourFn), 0);
    }

    // Every tick; active: connected, with a local player at x, y.
    void Tick(uint32_t nowMs, bool active, float x, float y) {
        using P = policy::PedRoomPolicy;
        if (active && known_ && P::Jumped(x - x_, y - y_)) {
            if (!holding_) GCIV_LOG("PedRoom: jump, no new passers-by for a moment");
            holding_ = true;
            sinceMs_ = nowMs;
            iv::SetPedDensityMultiplier(0.0f);
        }
        known_ = active;
        x_ = x;
        y_ = y;
        if (holding_ && (!active || nowMs - sinceMs_ >= P::kHoldMs)) Release();
    }

    void Release() {
        if (!holding_) return;
        holding_ = false;
        iv::SetPedDensityMultiplier(wanted_);
    }

    // The session ended: whoever ends it sets the density, so an old value must not follow it.
    void Forget() {
        holding_ = known_ = false;
        wanted_ = 1.0f;
    }

    bool Holding() const { return holding_; }

private:
    static void __cdecl OnSet(NativeContext* ctx) {
        auto& self = Instance();
        if (ctx && ctx->m_pArgs && ctx->m_nArgCount >= 1) std::memcpy(&self.wanted_, ctx->m_pArgs, sizeof(float));
        if (!self.holding_ && self.hook_.orig) self.hook_.orig(ctx);
    }

    native_hook::HookSlot hook_{};
    float wanted_ = 1.0f, x_ = 0, y_ = 0;
    uint32_t sinceMs_ = 0;
    bool holding_ = false, known_ = false;
};

} // namespace gciv
