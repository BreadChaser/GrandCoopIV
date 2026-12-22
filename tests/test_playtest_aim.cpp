#include "../src/shared/playtest_aim_policy.hpp"
#include <cassert>
#include <cmath>

int main() {
    using P = gciv::policy::PlaytestAimPolicy;

    assert(P::Choose(0, 0, 0, 0, {}) == -1);
    assert(P::Choose(0, 0, 0, 0, {{1, 0, 50, 0}}) == -1);   // out of range
    assert(P::Choose(0, 0, 0, 0, {{1, 0, 39, 0}}) == 0);

    // Heading 0 faces +Y: the farther ped in front beats a nearer one behind.
    assert(P::Choose(0, 0, 0, 0, {{1, 0, -5, 0}, {2, 0, 20, 0}}) == 1);
    // Heading 90 faces -X.
    assert(P::Choose(0, 0, 0, 90, {{1, 10, 0, 0}, {2, -30, 0, 0}}) == 1);
    // Nobody in front: nearest in range.
    assert(P::Choose(0, 0, 0, 0, {{1, 0, -9, 0}, {2, 0, -3, 0}}) == 1);
    // Both in front: nearer wins.
    assert(P::Choose(0, 0, 0, 0, {{1, 1, 30, 0}, {2, 0, 10, 0}}) == 1);

    assert(std::fabs(P::HeadingTo(0, 0, 0, 10) - 0.0f) < 0.01f);
    assert(std::fabs(P::HeadingTo(0, 0, -10, 0) - 90.0f) < 0.01f);
    assert(std::fabs(P::HeadingTo(0, 0, 0, -10) - 180.0f) < 0.01f);
    assert(std::fabs(P::HeadingTo(0, 0, 10, 0) - 270.0f) < 0.01f);

    // Replicas beat nearer / in-front ambient peds; without a replica in range, ambient is used.
    assert(P::Choose(0, 0, 0, 0, {{1, 0, 5, 0}, {2, 0, -30, 0, true}}) == 1);
    assert(P::Choose(0, 0, 0, 0, {{1, 0, 5, 0}, {2, 0, 90, 0, true}}) == 0);
    assert(P::Choose(0, 0, 0, 0, {{1, 0, 5, 0, true}, {2, 0, -3, 0, true}, {3, 0, 20, 0}}) == 0); // front replica

    // Friendlies are never targets: group members (even while fighting) and buddy models.
    using F = P::PedFacts;
    assert(!P::IsFriendly(F{}));                       // civilian or idle runner: a legal target
    assert(!P::IsFriendly(F{false, false, true}));     // a ped in combat is an enemy
    assert(P::IsFriendly(F{true, false, false}));
    assert(P::IsFriendly(F{true, false, true}));
    assert(P::IsFriendly(F{false, true, false}));
    assert(P::Targetable(false, F{}) && !P::Targetable(true, F{}));
    assert(!P::Targetable(false, F{true, false, false}) && !P::Targetable(false, F{false, true, false}));

    assert(!P::FoughtRecently(0, 5000) && P::FoughtRecently(1000, 1000 + P::kRecentCombatMs - 1));
    assert(!P::FoughtRecently(1000, 1000 + P::kRecentCombatMs));

    // Peds already fighting win over nearer / in-front idle ones, replica or not.
    assert(P::Choose(0, 0, 0, 0, {{1, 0, 5, 0}, {2, 0, 30, 0, false, true}}) == 1);
    assert(P::Choose(0, 0, 0, 0, {{1, 0, 5, 0, true}, {2, 0, 30, 0, false, true}}) == 1);
    assert(P::Choose(0, 0, 0, 0, {{1, 0, 5, 0, true}, {2, 0, -30, 0, true, true}, {3, 0, 20, 0, false, true}}) == 1);
    assert(P::Choose(0, 0, 0, 0, {{1, 0, 5, 0}, {2, 0, 60, 0, false, true}}) == 0); // fighter out of range

    // Result delay.
    assert(!P::ResultDue(1000, 1599) && P::ResultDue(1000, 1600));

    // Burst: another shot only while unhurt, alive, under the cap and after the gap.
    assert(!P::NeedsAnotherShot(1, 200, 200, false, 1000, 1249));
    assert(P::NeedsAnotherShot(1, 200, 200, false, 1000, 1250));
    assert(P::NeedsAnotherShot(2, 200, 200, false, 1000, 1300));
    assert(!P::NeedsAnotherShot(3, 200, 200, false, 1000, 2000));
    assert(P::NeedsAnotherShot(1, 200, 150, false, 1000, 2000));   // hurt: finish him
    assert(P::NeedsAnotherShot(9, 200, 20, false, 1000, 2000));
    assert(!P::NeedsAnotherShot(P::kMaxShots, 200, 20, false, 1000, 2000));
    assert(!P::NeedsAnotherShot(1, 200, 200, true, 1000, 2000));

    // Arena sizing and ring.
    assert(P::ArenaToSpawn(0) == 3 && P::ArenaToSpawn(4) == 2 && P::ArenaToSpawn(6) == 0 && P::ArenaToSpawn(9) == 0);
    for (size_t i = 0; i < 3; ++i) {
        float dx, dy;
        P::ArenaOffset(i, 3, 1, &dx, &dy);
        const float d = std::sqrt(dx * dx + dy * dy);
        assert(d >= 15.0f - 0.01f && d <= 20.0f + 0.01f);
    }

    // Key latch: one fire per press, re-arms on release.
    gciv::policy::PlaytestKeyLatch l;
    assert(!l.Press(0, false) && l.Press(0, true) && !l.Press(0, true) && !l.Press(0, true));
    assert(!l.Press(0, false) && l.Press(0, true));
    assert(l.Press(1, true) && !l.Press(99, true));

    // Gun check: melee / thrown / no ammo count as unarmed (weapon 13 = SMG, 7 = pistol, 1 = bat, 0 = fists).
    assert(P::NeedsGun(0, 100) && P::NeedsGun(13, 0) && P::NeedsGun(1, 1));
    assert(P::NeedsGun(7, 533));  // pistol: 0 damage from FIRE_PED_WEAPON in the rig
    assert(!P::NeedsGun(13, 240) && !P::NeedsGun(12, 10));
    // Targets: car occupants are skipped; a ped that shrugged off a full burst is set aside.
    assert(!P::Targetable(true, {}) && P::Targetable(false, {}));
    assert(P::BurstWasUseless(3, 200, 200, false));
    assert(!P::BurstWasUseless(2, 200, 200, false));
    assert(!P::BurstWasUseless(3, 200, 150, false));
    assert(!P::BurstWasUseless(3, 200, 200, true));
    {   // The ped under an objective blip beats a nearer fighting one.
        using P = gciv::policy::PlaytestAimPolicy;
        std::vector<P::Candidate> peds = {{1, 0, 5, 0, true, true}, {2, 0, 20, 0, true, false, true}};
        if (P::Choose(0, 0, 0, 0, peds) != 1) return 1;
        peds[1].y = 90;                               // out of range: the fighting one again
        if (P::Choose(0, 0, 0, 0, peds) != 0) return 1;
    }
    return 0;
}
