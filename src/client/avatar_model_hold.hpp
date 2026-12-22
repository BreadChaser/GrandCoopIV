#pragma once

#include "iv_natives.hpp"

#include <cstdint>

namespace gciv {

// Host: keeps the Partner's character loaded for as long as he is connected. Its textures are one block of
// 47 MB. Loaded early that works, but later, in a busy street, the game finds no such block any more: after a
// scene the Partner came back as a stand-in and stayed one. The request made for the spawn is simply kept,
// so nothing is ever waiting to load across a fade.
class AvatarModelHold {
public:
    // Instead of MARK_MODEL_AS_NO_LONGER_NEEDED, for a request that has been made.
    void Release(uint32_t model) {
        if (model != 0 && model != held_) iv::MarkModelAsNoLongerNeeded(model);
    }

    // The character has just been spawned from a request of ours.
    void Keep(uint32_t model) {
        if (model == held_) return;
        Drop();
        held_ = model;
        GCIV_LOG("AvatarHold: model 0x%08X stays loaded", model);
    }

    // Memory is short, the session is over or this is no longer the Host.
    void Drop() {
        if (held_ == 0) return;
        iv::MarkModelAsNoLongerNeeded(held_);
        GCIV_LOG("AvatarHold: model 0x%08X let go", held_);
        held_ = 0;
    }

    // Instead of REQUEST_MODEL. Only what is really still loaded needs no request.
    void Request(uint32_t model) {
        if (model == held_ && iv::HasModelLoaded(model)) return;
        if (model == held_) held_ = 0;
        iv::RequestModel(model);
    }

private:
    uint32_t held_ = 0;
};

} // namespace gciv
