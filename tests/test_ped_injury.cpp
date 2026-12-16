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

    // Kill follow-up: the replica reads dead a frame after the hit that killed it.
    assert(P::ShouldEscalateKill(true, 1000, 0, 1050));          // recent hit, no lethal sent
    assert(!P::ShouldEscalateKill(false, 1000, 0, 1050));        // still alive
    assert(!P::ShouldEscalateKill(true, 0, 0, 1050));            // we never hit it
    assert(!P::ShouldEscalateKill(true, 1000, 1000, 1050));      // lethal already sent
    assert(!P::ShouldEscalateKill(true, 1000, 0, 1000 + P::kKillFollowMs)); // crossfire later
    assert(P::ShouldEscalateKill(true, 1000, 10, 1050));        // old lethal stamp, new kill

    // Telemetry limiter: a replica taking environment damage every frame logs once per 2 s.
    assert(P::ShouldLogUnattributed(0, 5000));
    assert(!P::ShouldLogUnattributed(5000, 5025));
    assert(!P::ShouldLogUnattributed(5000, 5000 + P::kUnattributedLogMs - 1));
    assert(P::ShouldLogUnattributed(5000, 5000 + P::kUnattributedLogMs));
    assert(P::WantCollisionProof(true) && !P::WantCollisionProof(false));
    assert(P::WantCollisionProof(false, true) && P::WantCollisionProof(true, true));
    assert(P::RagdollProofActive(true, 0, 5000) && !P::RagdollProofActive(false, 0, 5000));
    assert(P::RagdollProofActive(false, 5500, 5499) && !P::RagdollProofActive(false, 5500, 5500));

    // Host side of a Partner hit: only a live, mapped original takes it; every other case is a
    // named drop (logged), so a lost partner kill always has a reason in the Host log.
    using H = P::HostHit;
    assert(P::ClassifyHostHit(false, 22, true, true, false) == H::Apply);
    assert(P::ClassifyHostHit(true, 22, true, true, false) == H::Ignore);
    assert(P::ClassifyHostHit(false, 0, true, true, false) == H::Ignore);
    assert(P::ClassifyHostHit(false, 22, false, false, false) == H::NotMapped);
    assert(P::ClassifyHostHit(false, 22, true, false, false) == H::Gone);
    assert(P::ClassifyHostHit(false, 22, true, true, true) == H::AlreadyDead);
    assert(P::HostHitText(H::Gone)[0] != '\0');
}
