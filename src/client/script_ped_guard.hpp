#pragma once

#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "script_native_hook.hpp"

#include <array>
#include <utility>

namespace gciv {

// Game scripts create a ped and go on to dress, arm and instruct him without looking whether he exists.
// These natives then read through a null pointer and the game is gone (seen in the cabaret at the start
// of faustin3). With no such ped there is nothing to set, so the call is skipped. All of them only set
// something and take the ped first; the list comes from their code in 1.2.0.59.
class ScriptPedGuard {
public:
    static ScriptPedGuard& Instance() {
        static ScriptPedGuard guard;
        return guard;
    }

    void Install() { InstallAll(std::make_index_sequence<kNatives.size()>{}); }

    void Uninstall() {
        for (auto& hook : hooks_) {
            if (hook.stub) InterlockedExchange(reinterpret_cast<volatile LONG*>(&hook.stub->detourFn), 0);
        }
    }

private:
    static constexpr std::array<uint32_t, 45> kNatives{
        0x1C623537u, // ADD_ARMOUR_TO_CHAR
        0x20266A86u, // FREEZE_CHAR_POSITION
        0x74576E37u, // FREEZE_CHAR_POSITION_AND_DONT_LOAD_COLLISION
        0x000A1FCEu, // SET_CHAR_ANIM_BLEND_OUT_DELTA
        0x245F424Fu, // SET_CHAR_ANIM_CURRENT_TIME
        0x52DA430Au, // SET_CHAR_ANIM_PLAYING_FLAG
        0x3C2A3334u, // SET_CHAR_ANIM_SPEED
        0x1C35407Fu, // SET_CHAR_AS_ENEMY
        0x30C54CD2u, // SET_CHAR_CAN_BE_KNOCKED_OFF_BIKE
        0x0F634F9Du, // SET_CHAR_CAN_SMASH_GLASS
        0x01F8116Cu, // SET_CHAR_DECISION_MAKER
        0x73CB1489u, // SET_CHAR_DECISION_MAKER_TO_DEFAULT
        0x4FB30DB6u, // SET_CHAR_DEFAULT_COMPONENT_VARIATION
        0x575E2880u, // SET_CHAR_HEALTH
        0x264009D3u, // SET_CHAR_KEEP_TASK
        0x08A453C9u, // SET_CHAR_MAX_HEALTH
        0x640E7764u, // SET_CHAR_MAX_MOVE_BLEND_RATIO
        0x45F32596u, // SET_CHAR_MAX_TIME_IN_WATER
        0x7110790Bu, // SET_CHAR_MAX_TIME_UNDERWATER
        0x7B44224Fu, // SET_CHAR_MONEY
        0x5FE95249u, // SET_CHAR_PROP_INDEX
        0x57390041u, // SET_CHAR_PROP_INDEX_TEXTURE
        0x47D9437Cu, // SET_CHAR_RANDOM_COMPONENT_VARIATION
        0x5F58606Au, // SET_CHAR_READY_TO_BE_EXECUTED
        0x2B416A06u, // SET_CHAR_READY_TO_BE_STUNNED
        0x6D9538E1u, // SET_CHAR_RELATIONSHIP
        0x61822A3Cu, // SET_CHAR_RELATIONSHIP_GROUP
        0x05C619D7u, // SET_CHAR_WANTED_BY_POLICE
        0x58FB0BC1u, // SET_CHAR_WILL_COWER_INSTEAD_OF_FLEEING
        0x2C9E0483u, // SET_CHAR_WILL_DO_DRIVEBYS
        0x7CFC39CBu, // SET_CHAR_WILL_LEAVE_CAR_IN_COMBAT
        0x1EF36397u, // SET_CHAR_WILL_MOVE_WHEN_INJURED
        0x5E8D08CEu, // SET_CHAR_WILL_REMAIN_ON_BOAT_AFTER_MISSION_ENDS
        0x2FD83FB5u, // SET_CHAR_WILL_USE_CARS_IN_COMBAT
        0x5F2F1680u, // SET_CHAR_WILL_USE_COVER
        0x6CF44DD6u, // SET_CURRENT_CHAR_WEAPON
        0x5AA1795Cu, // SET_PED_ALPHA
        0x3BF93ED7u, // SET_PED_DIES_WHEN_INJURED
        0x2BA92322u, // SET_PED_FORCE_VISUALISE_HEAD_DAMAGE_FROM_BULLETS
        0x20BB5507u, // SET_PED_HELI_PILOT_RESPECTS_MINIMUMM_HEIGHT
        0x2CB572B5u, // SET_PED_INSTANT_BLENDS_WEAPON_ANIMS
        0x05D800A4u, // SET_PED_IS_BLIND_RAGING
        0x67CC007Cu, // SET_PED_IS_DRUNK
        0x7E1C01D7u, // SET_PED_MOBILE_RING_TYPE
        0x2CD33526u, // SET_PED_SKIPS_COMPLEX_COVER_COLLISION_CHECKS
    };

    template <size_t... I>
    void InstallAll(std::index_sequence<I...>) {
        (native_hook::Install(hooks_[I], kNatives[I], &Checked<I>), ...);
    }

    template <size_t I>
    static void __cdecl Checked(NativeContext* ctx) {
        auto& self = Instance();
        if (ctx && ctx->m_pArgs && ctx->m_nArgCount >= 1) {
            const auto ped = *reinterpret_cast<const int32_t*>(ctx->m_pArgs);
            if (!IVHooks::Instance().IsValidPedHandle(ped)) {
                self.Skipped(I, ped);
                return;
            }
        }
        if (self.hooks_[I].orig) self.hooks_[I].orig(ctx);
    }

    void Skipped(size_t i, int32_t ped) {
        if (logged_[i]) return;
        logged_[i] = true;
        std::vector<iv::Ped> peds;
        iv::GetAllPedHandles(peds);
        GCIV_LOG("ScriptPedGuard: a script used ped %d, who does not exist (native 0x%08X, %u peds in the world)", ped,
                 kNatives[i], static_cast<unsigned>(peds.size()));
    }

    std::array<native_hook::HookSlot, kNatives.size()> hooks_{};
    std::array<bool, kNatives.size()> logged_{};
};

} // namespace gciv
