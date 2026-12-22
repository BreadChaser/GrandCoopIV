#pragma once

#include "protocol.hpp"

#include <cstdint>

namespace gciv::policy {

// A guest who sits on the Host's screen sits on the Partner's too, on the same chair. The game finds the
// chair by itself; where it finds none the copy stands, as before.
struct PedSitPolicy {
    static constexpr uint32_t kRetryMs = 2000;
    static constexpr uint8_t kTries = 3;
    static constexpr float kChairM = 1.5f; // the chair must be the one the Host's guest sits on

    enum class Act { None, Sit, Hold, StandUp };

    struct State {
        uint32_t triedMs = 0;
        uint8_t tries = 0;
        bool seated = false;
    };

    static bool Wants(uint16_t flags) {
        return (flags & NPF_SITTING) && !(flags & (NPF_DEAD | NPF_IN_VEHICLE | NPF_RAGDOLL | NPF_IN_COMBAT | NPF_SHOOTING));
    }

    // sitting: the copy sits now; offM: how far from the Host's guest.
    static Act Step(State& s, bool wants, bool sitting, float offM, uint32_t nowMs) {
        if (!wants) {
            const bool was = s.seated;
            s = {};
            return was ? Act::StandUp : Act::None;
        }
        if (sitting && offM < kChairM) {
            s.seated = true;
            return Act::Hold;
        }
        const bool waiting = s.tries > 0 && nowMs - s.triedMs < kRetryMs;
        if (waiting) return Act::Hold;
        if (s.tries >= kTries) {
            const bool was = s.seated || sitting;
            s.seated = false;
            return was ? Act::StandUp : Act::None;
        }
        ++s.tries;
        s.triedMs = nowMs;
        s.seated = true;
        return Act::Sit;
    }
};

} // namespace gciv::policy
