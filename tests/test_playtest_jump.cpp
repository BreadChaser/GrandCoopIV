#include "../src/shared/playtest_jump_policy.hpp"
#include <cassert>

int main() {
    using P = gciv::policy::PlaytestJumpPolicy;
    assert(P::IsTarget(28, false));   // Faustin contact
    assert(P::IsTarget(26, false));   // contact
    assert(P::IsTarget(0, false));    // objective
    assert(P::IsTarget(8, false));    // objective
    assert(!P::IsTarget(91, false));  // car wash
    assert(!P::IsTarget(56, false));  // not an objective outside missions
    assert(P::IsTarget(56, true));    // any non-contact mission blip is an objective in a mission

    std::vector<P::Target> t = {{28, 5, 0, 0}, {0, 9, 0, 0}, {26, 1, 0, 0}, {28, 2, 0, 0}};
    P::Sort(t);
    assert(t[0].sprite == 0);
    assert(t[1].sprite == 26);
    assert(t[2].sprite == 28 && t[2].x == 2);
    assert(t[3].sprite == 28 && t[3].x == 5);

    assert(P::NextIndex(0, 0) == 0);
    assert(P::NextIndex(0, 3) == 0);
    assert(P::NextIndex(4, 3) == 1);

    // Stance is restored while the jump is pending and for kSettleMs after landing, then left alone.
    assert(P::InSettleWindow(1000, 0, 1500));
    assert(P::InSettleWindow(0, 1000, 1000 + P::kSettleMs));
    assert(!P::InSettleWindow(0, 1000, 1001 + P::kSettleMs));
    assert(!P::InSettleWindow(0, 0, 5000));

    // Regression: a Ctrl+F12 press with no blips opens the settle window too (stance restored), but
    // never forces control/unfreeze because the Host did not move.
    const uint32_t stamp = P::SettleStart(7000);
    assert(stamp == 7000 && P::SettleStart(0) == 1);
    assert(P::InSettleWindow(0, stamp, 7000 + P::kSettleMs));
    assert(!P::InSettleWindow(0, stamp, 7001 + P::kSettleMs));
    assert(!P::RestoresControl(false));
    assert(P::RestoresControl(true));
}
