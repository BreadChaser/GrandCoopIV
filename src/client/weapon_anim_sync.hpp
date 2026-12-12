#pragma once

#include "../shared/remote_anim_policy.hpp"
#include "iv_natives.hpp"

namespace gciv {

class ReloadPlayback {
public:
    static bool Capture(iv::Ped ped, uint32_t weapon) {
        const char* dictionary = policy::RemoteAnimPolicy::ReloadDictionary(weapon);
        return dictionary && (iv::IsCharPlayingAnim(ped, dictionary, "Reload") ||
                              iv::IsCharPlayingAnim(ped, dictionary, "Reload_Crouch"));
    }

    bool Tick(iv::Ped ped, const PlayerStatePayload& player) {
        const bool wantsReload = policy::RemoteAnimPolicy::ShouldPlayReload(player.flags);
        const char* dictionary = wantsReload ? policy::RemoteAnimPolicy::ReloadDictionary(player.weaponHash)
                                             : nullptr;
        if (dictionary_ != dictionary || (dictionary && weapon_ != player.weaponHash)) {
            Reset();
            dictionary_ = dictionary;
            weapon_ = player.weaponHash;
            if (dictionary_ && !iv::HaveAnimsLoaded(dictionary_)) {
                iv::RequestAnims(dictionary_);
                requested_ = true;
            }
        }
        if (!dictionary_) return false;
        if (!started_ && iv::HaveAnimsLoaded(dictionary_)) {
            started_ = true;
            iv::ClearCharTasks(ped);
            const char* animation = (player.flags & PF_DUCKING) ? "Reload_Crouch" : "Reload";
            iv::TaskPlayUpperBodyAnim(ped, animation, dictionary_, -1);
#if defined(GCIV_DEV_TELEMETRY)
            GCIV_LOG("Player animation: reload id=%u weapon=%u clip='%s'", player.playerId, player.weaponHash, animation);
#endif
        }
        return true;
    }

    void Reset() {
        if (requested_) iv::RemoveAnims(dictionary_);
        *this = {};
    }

private:
    const char* dictionary_ = nullptr;
    uint32_t weapon_ = 0;
    bool requested_ = false;
    bool started_ = false;
};

} // namespace gciv
