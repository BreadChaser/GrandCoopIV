#include "../src/shared/ped_sit_policy.hpp"
#include <cassert>

int main() {
    using namespace gciv;
    using P = policy::PedSitPolicy;
    using A = P::Act;
    assert(P::Wants(NPF_SITTING) && !P::Wants(0) && !P::Wants(NPF_SITTING | NPF_DEAD) && !P::Wants(NPF_SITTING | NPF_IN_COMBAT));
    P::State s;
    assert(P::Step(s, false, false, 0, 100) == A::None);
    assert(P::Step(s, true, false, 0, 1000) == A::Sit && P::Step(s, true, false, 0, 1500) == A::Hold);
    assert(P::Step(s, true, true, 0.3f, 2000) == A::Hold && P::Step(s, true, true, 0.3f, 90000) == A::Hold);
    assert(P::Step(s, false, true, 0.3f, 90100) == A::StandUp && P::Step(s, false, false, 0, 90200) == A::None);
    // No chair, or one across the room: three tries, then he stands as before.
    s = {};
    assert(P::Step(s, true, false, 0, 1000) == A::Sit && P::Step(s, true, true, 4, 3000) == A::Sit);
    assert(P::Step(s, true, true, 4, 5000) == A::Sit && P::Step(s, true, true, 4, 7000) == A::StandUp);
    assert(P::Step(s, true, false, 0, 9000) == A::None && P::Step(s, true, false, 0, 99000) == A::None);
}
