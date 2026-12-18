#include "../src/shared/remote_fall_policy.hpp"
#include <cassert>

int main() {
    using F = gciv::policy::RemoteFallPolicy;

    // A one-sample ragdoll blip is never replayed.
    {
        F::RagdollGate g;
        assert(!g.Update(false, true, 1000));
        assert(!g.Update(false, false, 1050));
        assert(!g.Update(false, true, 1100));
    }
    // A sustained flag replays, then stops at the cap and stays up until the flag drops.
    {
        F::RagdollGate g;
        assert(!g.Update(false, true, 1000));
        assert(g.Update(false, true, 1000 + F::kMinFlagMs));
        assert(g.Update(false, true, 1000 + F::kMaxReplayMs));
        assert(!g.Update(false, true, 1000 + F::kMinFlagMs + F::kMaxReplayMs));
        assert(!g.Update(false, true, 60000));  // stuck flag: no endless fall/get-up loop
        assert(!g.Update(false, false, 60050)); // flag drops
        assert(!g.Update(false, true, 61000));  // new episode inside cooldown or debounce
        assert(g.Update(false, true, 61000 + F::kCooldownMs + F::kMinFlagMs));
    }
    // Two falls closer together than the cooldown replay only the first.
    {
        F::RagdollGate g;
        g.Update(false, true, 1000);
        assert(g.Update(false, true, 1200));
        assert(!g.Update(false, false, 1700));
        g.Update(false, true, 1800);
        assert(!g.Update(false, true, 1950));
        assert(g.Update(false, true, 1700 + F::kCooldownMs));
    }
    // Dead senders are held for good; wrap-safe near 32-bit overflow.
    {
        F::RagdollGate g;
        assert(g.Update(true, false, 5));
        assert(g.Update(true, true, 600000));
        assert(!g.Update(false, false, 600100));
        F::RagdollGate w;
        const uint32_t t = 0xFFFFFF00u;
        assert(!w.Update(false, true, t));
        assert(w.Update(false, true, t + F::kMinFlagMs));
        assert(!w.Update(false, true, t + F::kMinFlagMs + F::kMaxReplayMs));
    }

    // Sunk replica detection: below the sender's pose only, never above or non-finite.
    assert(F::IsSunk(10.0f, 12.0f));
    assert(!F::IsSunk(11.0f, 12.0f));
    assert(!F::IsSunk(15.0f, 12.0f));
    assert(!F::IsSunk(0.0f / 0.0f, 12.0f));

    assert(!F::RelaxBlocked(0, 1000));
    assert(F::RelaxBlocked(2500, 1000));
    assert(!F::RelaxBlocked(2500, 2500));

    // Unwanted local ragdoll recovery: waits for threshold, respects cooldown, ignores allowed falls.
    {
        F::UnwantedRagdoll u;
        assert(!u.Update(true, true, 1000));  // allowed ragdoll never triggers recovery
        assert(!u.Update(true, true, 5000));
        assert(!u.Update(true, false, 6000)); // starts timer
        assert(!u.Update(true, false, 6000 + F::kUnwantedRagdollRecoverMs - 1));
        assert(u.Update(true, false, 6000 + F::kUnwantedRagdollRecoverMs)); // recovers
        // Immediately ragdolling again is held off by cooldown even past recover threshold
        assert(!u.Update(true, false, 6000 + F::kUnwantedRagdollRecoverMs + 50));
        assert(!u.Update(true, false, 6000 + F::kUnwantedRagdollRecoverMs + F::kUnwantedRagdollRecoverMs + 50));
        assert(u.Update(true, false, 6000 + F::kUnwantedRagdollRecoverMs + F::kUnwantedRagdollCooldownMs));
        // Standing back up resets the timer
        assert(!u.Update(false, false, 9000));
        assert(!u.Update(true, false, 9100));
        assert(!u.Update(true, false, 9100 + F::kUnwantedRagdollRecoverMs - 10));
    }
    return 0;
}
