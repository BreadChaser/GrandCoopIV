#include "../src/shared/bug_report_input_policy.hpp"
#include <cassert>

int main() {
    using P = gciv::policy::BugReportInputPolicy;
    using S = P::State;
    using A = P::Action;

    // Idle: nothing is captured, so walking keys never reach the text field.
    assert(!P::CapturesInput(S::Idle) && P::CapturesInput(S::Typing));
    assert(P::OnKeys(S::Idle, {}) == A::None);

    // Enter starts typing; a second Enter sends.
    assert(P::OnKeys(S::Idle, {false, true, false}) == A::BeginTyping);
    assert(P::OnKeys(S::Typing, {false, true, false}) == A::Send);

    // F10 (and Escape) close from either state, and win over Enter pressed on the same tick.
    assert(P::OnKeys(S::Idle, {true, false, false}) == A::Close);
    assert(P::OnKeys(S::Typing, {true, false, false}) == A::Close);
    assert(P::OnKeys(S::Typing, {false, false, true}) == A::Close);
    assert(P::OnKeys(S::Typing, {true, true, false}) == A::Close);

    // An untouched idle panel times out; a typing one never does.
    assert(!P::IdleExpired(S::Idle, 1000, 1000 + P::kIdleTimeoutMs - 1));
    assert(P::IdleExpired(S::Idle, 1000, 1000 + P::kIdleTimeoutMs));
    assert(!P::IdleExpired(S::Typing, 1000, 1000 + 10 * P::kIdleTimeoutMs));
    return 0;
}
