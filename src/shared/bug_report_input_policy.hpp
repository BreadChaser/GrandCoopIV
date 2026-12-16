#pragma once

#include <cstdint>

namespace gciv::policy {

// F10 bug-report panel. Opening it must not take the game away from the player: it starts Idle
// (no key capture, walking and camera keep working, no cursor) and only a deliberate Enter makes
// it Typing, which is the one state that captures keys. F10 or Escape close it from either state;
// Enter while Typing sends the report.
struct BugReportInputPolicy {
    enum class State : uint8_t { Idle, Typing };
    enum class Action : uint8_t { None, Close, BeginTyping, Send };

    struct Keys {
        bool f10 = false;
        bool enter = false;
        bool escape = false;
    };

    static constexpr uint32_t kIdleTimeoutMs = 8000;

    static Action OnKeys(State s, const Keys& k) {
        if (k.f10 || k.escape) return Action::Close;
        if (!k.enter) return Action::None;
        return s == State::Typing ? Action::Send : Action::BeginTyping;
    }

    // Only a focused text field owns the keyboard and locks player controls.
    static constexpr bool CapturesInput(State s) { return s == State::Typing; }

    // An untouched idle panel goes away by itself instead of lingering on screen.
    static bool IdleExpired(State s, uint32_t openedMs, uint32_t nowMs) {
        return s == State::Idle && nowMs - openedMs >= kIdleTimeoutMs;
    }
};

} // namespace gciv::policy
