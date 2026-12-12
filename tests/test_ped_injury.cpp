#include "../src/shared/ped_combat_policy.hpp"
#include <cassert>
#include <initializer_list>

int main() {
    using P = gciv::policy::PedCombatPolicy;
    uint32_t hp = 198;
    // The shop mission leaves the actor alive during the scripted injury.
    for (int sample : {60, 37, 34, 26, 19, 11, 4, 1, 100, 101, 1000}) {
        assert(P::ReconcileLivingHealth(sample, 0, 123, hp));
        assert(hp == static_cast<uint32_t>(sample));
        assert(!P::CaptureHit(hp, sample, false, false, true).damage);
        assert(!P::ReconcileLivingHealth(sample, 0, 124, hp));
    }
    for (int invalid : {-1, 0, 1001}) {
        assert(!P::ReconcileLivingHealth(invalid, 0, 125, hp));
        assert(hp == 1000);
    }
    hp = 198;
    assert(!P::ReconcileLivingHealth(34, 1500, 1499, hp) && hp == 198);
    assert(P::ReconcileLivingHealth(34, 1500, 1500, hp) && hp == 34);
    assert(P::CaptureHit(hp, 30, false, false, true).damage == 4);
    assert(!P::ReconcileLivingHealth(26, 100, UINT32_MAX - 100, hp));
    assert(P::ReconcileLivingHealth(26, 100, 100, hp));
}
