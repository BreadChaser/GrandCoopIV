#include "../src/shared/remote_catchup_policy.hpp"
#include <cassert>
#include <cmath>

int main() {
    using P = gciv::policy::RemoteCatchupPolicy;
    // Regression: a sprinting copy 8 m behind is caught up, not teleported.
    assert(P::SnapDistance(7.0f) > 8.0f);
    assert(P::SnapDistance(0.0f) == P::kStandingSnapM);

    // Behind / ahead along the run direction (+x).
    assert(std::fabs(P::AlongError(0, 0, 3, 0, 7, 0) - 3.0f) < 1e-4f);
    assert(std::fabs(P::AlongError(0, 0, -2, 1, 7, 0) + 2.0f) < 1e-4f);
    assert(P::AlongError(0, 0, 3, 0, 0, 0) == 0.0f);
    assert(std::fabs(P::SpeedMultiplier(3.0f, 7.0f) - 1.45f) < 1e-4f);
    assert(P::SpeedMultiplier(9.0f, 7.0f) == P::kMaxMult);
    assert(P::SpeedMultiplier(-5.0f, 7.0f) == P::kMinMult);
    assert(P::SpeedMultiplier(5.0f, 0.2f) == 1.0f);           // standing: normal speed
    assert(!P::ShouldApply(1.0f, 1.02f) && P::ShouldApply(1.0f, 1.05f));

    // A straight sprint keeps its task; a turn, a mode change or the timeout re-issues it.
    assert(!P::NeedsRetask(false, false, 400, 8, 0, 10, 0.5f));
    assert(P::NeedsRetask(false, false, 1000, 8, 0, 6, 4));
    assert(!P::NeedsRetask(false, false, 100, 8, 0, 6, 4));    // not twice within 200 ms
    assert(P::NeedsRetask(false, true, 10, 8, 0, 8, 0));
    assert(P::NeedsRetask(true, false, 0, 0, 0, 0, 0));
    assert(P::NeedsRetask(false, false, P::kRetaskMs, 8, 0, 8, 0));

    // During the run-up only a real turn re-issues the order.
    assert(!P::NeedsRetask(false, false, 400, 8, 0, 8, 5));
    assert(P::NeedsRetask(false, false, 400, 8, 0, 0, 8));
    assert(P::NeedsRetask(false, false, 1000, 8, 0, 8, 5));

    // Regression: walk, run and sprint were ordered one after the other while the player sped up,
    // each restarting the copy from standing (1.5 s late, 4 m behind).
    assert(P::WaitForGait(true, 0.8f, 0.2f, 50) && !P::WaitForGait(true, 2.7f, 0.2f, 50));
    assert(!P::WaitForGait(true, 0.8f, 0.2f, 200) && !P::WaitForGait(false, 0.8f, 0.2f, 50));
    assert(!P::WaitForGait(true, 0.8f, 3.0f, 50));
    assert(P::Gait(false, true, 2.7f, 0.2f, 0, 5000) == 3);
    assert(P::Gait(true, false, 5.0f, 1.0f, 3, 300) == 3);
    assert(P::Gait(true, false, 5.0f, 1.0f, 3, 1000) == 4);
    assert(P::Gait(false, false, 1.4f, 0.3f, 3, 300) == 2);   // slowing to a walk is not held back
    assert(P::Gait(true, false, 5.0f, 1.0f, 2, 100) == 4);

    // Always carried at the player's speed while they move.
    float vx = 0, vy = 0;
    assert(P::CarryVelocity(5, 0, 0.5f, 0, vx, vy) && std::fabs(vx - 6.5f) < 1e-4f && vy == 0.0f);
    assert(P::CarryVelocity(5, 0, 0, 0, vx, vy) && vx == 5.0f);
    assert(P::CarryVelocity(5, 0, 4.0f, 0, vx, vy) && vx == 8.0f);  // pull is capped
    assert(!P::CarryVelocity(0.5f, 0, 1.0f, 0, vx, vy));

    // After a stop: slide in, do not walk back; far off it still walks.
    assert(P::SettleVelocity(0.0f, -0.4f, 0, 100, vx, vy) && std::fabs(vx + 2.0f) < 1e-4f);
    assert(P::SettleVelocity(0.0f, 1.0f, 0, 100, vx, vy) && vx == P::kSettleMaxMps);
    assert(!P::SettleVelocity(0.0f, 0.05f, 0, 100, vx, vy) && !P::SettleVelocity(0.0f, 3.0f, 0, 100, vx, vy));
    assert(!P::SettleVelocity(0.0f, 0.48f, 0, 1000, vx, vy)); // regression: blocked copy shoved until it fell
    assert(!P::SettleVelocity(2.0f, 0.4f, 0, 100, vx, vy));
    return 0;
}
