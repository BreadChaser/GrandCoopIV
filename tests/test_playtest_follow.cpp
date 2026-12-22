#include "../src/shared/playtest_follow_policy.hpp"
#include <cassert>

int main() {
    using F = gciv::policy::PlaytestFollow;
    F f;
    F::Point me{0, 0, 0}, go{};
    assert(f.Update(me, {5, 0, 0}, go) == F::Move::Stand);          // close: wait
    // The target walks 40 m east, then 40 m north round a corner; the follower must take the corner.
    float x = 5, y = 0, cornerMiss = 99, closest = 99;
    for (int i = 0; i < 1400; ++i) {
        if (x < 40) x += 0.07f; else if (y < 40) y += 0.07f;
        const F::Point t{x, y, 0};
        const auto m = f.Update(me, t, go);
        const float d = F::Dist(me, go), step = m == F::Move::Stand ? 0.0f : m == F::Move::Walk ? 0.08f : 0.2f;
        if (d > 0.01f) { me.x += (go.x - me.x) / d * std::fmin(step, d); me.y += (go.y - me.y) / d * std::fmin(step, d); }
        cornerMiss = std::fmin(cornerMiss, F::Dist(me, {40, 0, 0}));
        closest = std::fmin(closest, i > 50 ? F::Dist(me, t) : 99);
    }
    assert(cornerMiss < 2.0f);                    // did not cut across
    assert(closest > 6.0f);                       // never on his heels
    assert(f.Behind(me) < F::kRunBeyond + 1.0f);  // and did not lose him
    F far;
    assert(far.Update({0, 0, 0}, {60, 0, 0}, go) == F::Move::Run);
    F::Point none{};
    assert(!far.CatchUp({0, 0, 0}, none));
    for (int i = 0; i <= 40; ++i) far.Update({0, 0, 0}, {60.0f + i, 0, 0}, go);
    F::Point to{};
    assert(far.CatchUp({0, 0, 0}, to) && to.x > 80.0f && to.x < 90.0f);
    assert(!far.CatchUp(to, to));
}
