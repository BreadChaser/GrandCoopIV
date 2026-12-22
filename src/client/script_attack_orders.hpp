#pragma once

#include "iv_natives.hpp"
#include "script_native_hook.hpp"
#include "../shared/ped_combat_policy.hpp"

#include <array>
#include <cstdint>
#include <unordered_set>

namespace gciv {

// Host: which peds a script has set on the player. Not every enemy gets a red marker, and one who only
// ever misses would otherwise never count as an enemy (PedCombatPolicy::IsEnemy).
// iv:: calls bypass these hooks: whoever creates an enemy in this mod calls Note().
class ScriptAttackOrders {
public:
    static ScriptAttackOrders& Instance() {
        static ScriptAttackOrders orders;
        return orders;
    }

    void Install() {
        native_hook::Install(hooks_[0], 0x1F157FD3u, &OnTarget<0>);   // TASK_COMBAT
        native_hook::Install(hooks_[1], 0x56F04A05u, &OnTarget<1>);   // TASK_COMBAT_TIMED
        native_hook::Install(hooks_[2], 0x08022967u, &OnTarget<2>);   // TASK_SHOOT_AT_CHAR
        native_hook::Install(hooks_[3], 0x3FB22EE2u, &OnTarget<3>);   // TASK_DRIVE_BY
        native_hook::Install(hooks_[4], 0x6D9538E1u, &OnRelationship); // SET_CHAR_RELATIONSHIP
    }

    void Uninstall() {
        for (auto& hook : hooks_) {
            if (hook.stub) InterlockedExchange(reinterpret_cast<volatile LONG*>(&hook.stub->detourFn), 0);
        }
    }

    void Note(iv::Ped ped) { attackers_.insert(ped); }
    bool Has(iv::Ped ped) const { return attackers_.count(ped) != 0; }

    // Handles are not reused at once; forget those whose ped is gone.
    void Prune() {
        for (auto it = attackers_.begin(); it != attackers_.end();) {
            it = iv::DoesCharExist(*it) ? std::next(it) : attackers_.erase(it);
        }
    }

private:
    static int32_t Arg(const NativeContext* ctx, uint32_t i) {
        return static_cast<const int32_t*>(static_cast<const void*>(ctx->m_pArgs))[i];
    }

    template<size_t I>
    static void __cdecl OnTarget(NativeContext* ctx) {
        auto& self = Instance();
        // Ped 0 is a step in a task sequence, not a ped.
        if (ctx && ctx->m_pArgs && ctx->m_nArgCount >= 2 && Arg(ctx, 0) != 0 && Arg(ctx, 1) != 0 &&
            Arg(ctx, 1) == iv::GetLocalPlayerPed()) self.Order(Arg(ctx, 0));
        if (self.hooks_[I].orig) self.hooks_[I].orig(ctx);
    }

    static void __cdecl OnRelationship(NativeContext* ctx) {
        using Policy = policy::PedCombatPolicy;
        auto& self = Instance();
        if (ctx && ctx->m_pArgs && ctx->m_nArgCount >= 3 && Arg(ctx, 0) != 0) {
            switch (Policy::FeelingFor(static_cast<uint32_t>(Arg(ctx, 1)), static_cast<uint32_t>(Arg(ctx, 2)))) {
                case Policy::Feeling::Hates: self.Order(Arg(ctx, 0)); break;
                case Policy::Feeling::Likes: self.attackers_.erase(Arg(ctx, 0)); break;
                case Policy::Feeling::Unsaid: break;
            }
        }
        if (self.hooks_[4].orig) self.hooks_[4].orig(ctx);
    }

    void Order(iv::Ped ped) {
        const bool added = attackers_.insert(ped).second;
#ifdef GCIV_PLAYTEST
        if (added) GCIV_LOG("Combat: a script set ped %d on the player", ped);
#else
        (void)added;
#endif
    }

    std::array<native_hook::HookSlot, 5> hooks_{};
    std::unordered_set<iv::Ped> attackers_;
};

} // namespace gciv
