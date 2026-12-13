#include "../src/shared/reinforcement_policy.hpp"
#include <cassert>

int main() {
    using R = gciv::policy::Reinforcements;
    assert(!R::Allowance(1, 0, 20));
    assert(R::Allowance(2, 0, 20) == 1);
    assert(R::Allowance(5, 0, 20) == 2);
    assert(R::Allowance(5, 2, 20) == 2);
    assert(!R::Allowance(5, 4, 20));
    assert(!R::Allowance(2, 4, 20));
    assert(R::Allowance(15, 9, 20) == 1);
    assert(!R::Allowance(20, 10, 20));
    assert(R::Allowance(5, 0, 69) == 1);
    assert(!R::Allowance(5, 0, 70));
    gciv::WorldStatePayload w{};
    w.timestampMs = 100;
    w.blipCount = 1;
    w.blips[0] = {10,20,30,1,1,1,0};
    assert(!R::Marked(w, 150, 10,20,30));
    w.inMission = 1;
    assert(R::Marked(w, 500, 11,20,30));
    assert(!R::Marked(w, 900, 10,20,30));
    assert(!R::Marked(w, 500, 10,20,34));
    w.blips[0].color = 3;
    assert(!R::Marked(w, 500, 10,20,30));
    w.blips[0].color = 1;
    w.blips[0].isMission = 0;
    assert(!R::Marked(w, 500, 10,20,30));
}
