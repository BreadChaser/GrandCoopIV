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
    assert(P::NeedsRetask(false, false, 400, 8, 0, 6, 4));
    assert(!P::NeedsRetask(false, false, 100, 8, 0, 6, 4));    // not twice within 200 ms
    assert(P::NeedsRetask(false, true, 10, 8, 0, 8, 0));
    assert(P::NeedsRetask(true, false, 0, 0, 0, 0, 0));
    assert(P::NeedsRetask(false, false, P::kRetaskMs, 8, 0, 8, 0));
    return 0;
}
