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
}
