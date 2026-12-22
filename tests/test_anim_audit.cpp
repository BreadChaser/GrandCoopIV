#include "../src/shared/anim_audit_policy.hpp"
#include <cassert>

using namespace gciv;

int main() {
    using P = gciv::policy::AnimAuditPolicy;
    P::Event ev[P::kChannels];
    P::State s;
    const uint8_t run = P::Wanted(PF_ON_FOOT_RUN, 5.0f);
    assert(run == (1u << P::Move));
    assert(P::Wanted(PF_IN_VEHICLE, 20.0f) == ((1u << P::InCar) | (1u << P::Wheels)));  // driving is not "moving on foot"
    P::Observed still{false, false, false, false, false, false, 0.0f};
    P::Observed walking = still; walking.speed = 3.0f;

    // Short lag is not reported.
    assert(P::Update(s, run, P::Got(still), 1000, ev) == 0);
    assert(P::Update(s, run, P::Got(walking), 1500, ev) == 0);

    // Frozen copy while the player runs: reported once at 3 s, not again.
    assert(P::Update(s, run, P::Got(still), 2000, ev) == 0);
    assert(P::Update(s, run, P::Got(still), 5000, ev) == 1 && ev[0].channel == P::Move && ev[0].ongoing && ev[0].wanted);
    assert(P::Update(s, run, P::Got(still), 9000, ev) == 0);
    int m = P::Update(s, run, P::Got(walking), 9100, ev);                  // its end carries the length
    assert(m == 1 && ev[0].channel == P::Move && !ev[0].ongoing && ev[0].ms == 7100);

    // A 1.2 s crouch mismatch is reported when it ends, with the wanted state.
    const uint8_t crouch = P::Wanted(PF_DUCKING, 0.0f);
    assert(P::Update(s, crouch, P::Got(still), 10000, ev) == 0);
    assert(P::Update(s, crouch, P::Got(still), 11200, ev) == 0);
    P::Observed ducked = still; ducked.crouch = true;
    int n = P::Update(s, crouch, P::Got(ducked), 11300, ev);
    assert(n == 1 && ev[0].channel == P::Crouch && ev[0].wanted && !ev[0].ongoing && ev[0].ms == 1300);

    // Copy still crouched after the player stood up: reported with wanted=false.
    assert(P::Update(s, 0, P::Got(ducked), 12000, ev) == 0);
    n = P::Update(s, 0, P::Got(still), 13000, ev);
    assert(n == 1 && ev[0].channel == P::Crouch && !ev[0].wanted && ev[0].ms == 1000);

    // The copy still moving after the player stopped is fine (catching up).
    P::State t;
    assert(P::Update(t, 0, P::Got(walking), 1000, ev) == 0);
    assert(P::Update(t, 0, P::Got(walking), 9000, ev) == 0);

    // Copy left standing outside the car while the player drives.
    P::State u;
    const uint8_t car = P::Wanted(PF_IN_VEHICLE, 0.0f);
    assert(P::Update(u, car, P::Got(still), 100, ev) == 0);
    n = P::Update(u, car, P::Got(still), 3200, ev);
    assert(n == 1 && ev[0].channel == P::InCar && ev[0].ongoing);
    // Copy of a driven car with its wheels off the road for 3 s.
    P::State w;
    const uint8_t driving = P::Wanted(PF_IN_VEHICLE, 15.0f);
    assert(driving & (1u << P::Wheels));
    P::Observed floating = still; floating.inCar = true; floating.carOnWheels = false;
    P::Observed grounded = floating; grounded.carOnWheels = true;
    assert(P::Update(w, driving, P::Got(grounded), 100, ev) == 0);
    assert(P::Update(w, driving, P::Got(floating), 200, ev) == 0);
    n = P::Update(w, driving, P::Got(floating), 3300, ev);
    assert(n == 1 && ev[0].channel == P::Wheels && ev[0].ongoing);
    assert(!(P::Wanted(PF_IN_VEHICLE, 1.0f) & (1u << P::Wheels)));     // parked: no check
    P::State x;                                                          // a real jump's short air time is fine
    assert(P::Update(x, driving, P::Got(floating), 1000, ev) == 0);
    assert(P::Update(x, driving, P::Got(grounded), 1600, ev) == 0);

    // A dead player's copy lies in ragdoll instead of being killed: that is a match, not a miss.
    P::State d;
    P::Observed lying = still; lying.ragdoll = true;
    const uint32_t deadFlags[] = {PF_DEAD, PF_DEAD | PF_RAGDOLL};
    for (uint32_t flags : deadFlags) {
        const uint8_t dead = P::Wanted(flags, 0.0f);
        assert(P::Update(d, dead, P::Settle(flags, dead, P::Got(lying)), 1000 + flags, ev) == 0);
        assert(P::Update(d, dead, P::Settle(flags, dead, P::Got(lying)), 9000 + flags, ev) == 0);
    }
    // A copy left standing over its dead player is still reported.
    P::State e;
    const uint8_t dead = P::Wanted(PF_DEAD, 0.0f);
    assert(P::Update(e, dead, P::Settle(PF_DEAD, dead, P::Got(still)), 100, ev) == 0);
    n = P::Update(e, dead, P::Settle(PF_DEAD, dead, P::Got(still)), 3200, ev);
    assert(n == 1 && ev[0].channel == P::Dead && ev[0].ongoing);
    return 0;
}
