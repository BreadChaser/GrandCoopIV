#include "../src/shared/remote_anim_policy.hpp"
#include "../src/shared/remote_protagonist_policy.hpp"

#include <cassert>

using namespace gciv;
using Watch = policy::ProtagonistWalkWatch;
using Action = Watch::Action;

int main() {
    using Anim = policy::RemoteAnimPolicy;
    using Task = Anim::FootTask;
    // After a lift or hard snap dispatch a new task even at the exact target.
    assert(Anim::SelectFootTask(true, 0, 1.2f, 0, true, false) == Task::Walk);
    assert(Anim::SelectFootTask(true, 0, 0, 2, true, false) == Task::Walk);
    assert(Anim::SelectFootTask(true, 0, 0, 0, true, false) == Task::Stand);
    assert(Anim::SelectFootTask(true, 0, 0, 0, false, true) == Task::Stand);
    assert(Anim::SelectFootTask(true, 0, 0, 0, false, false) == Task::Keep);
    assert(Anim::SelectFootTask(false, 0, 0, 0, false, true) == Task::Clear);
    assert(Anim::SelectFootTask(true, PF_JUMPING, 3, 2, true, false) == Task::Keep);
    assert(Anim::SelectFootTask(true, PF_RELOADING, 0, 0, true, true) == Task::Keep);

    // A CE player is still animated at the shorter NPC cutoffs.
    // Fast cars must still warp. Cross rollover during a slow transition.
    const uint32_t start = 0xfffffc00u;
    assert(!Anim::ShouldUseSmoothCarEnter(2, 1, start, start + 1800));
    assert(Anim::ShouldUseSmoothCarEnter(2, 1, start, start + 2999, true));
    assert(!Anim::ShouldUseSmoothCarEnter(2, 1, start, start + 3000, true));
    assert(!Anim::ShouldUseSmoothCarEnter(2, 3, start, start + 200, true));
    assert(!Anim::ShouldUseSmoothCarExit(1, start, start + 1400));
    assert(Anim::ShouldUseSmoothCarExit(1, start, start + 2399, true));
    assert(!Anim::ShouldUseSmoothCarExit(1, start, start + 2400, true));
    assert(!Anim::ShouldUseSmoothCarExit(3, start, start + 200, true));

    // A frozen slot teleports every metre. No movement between corrections.
    // Cross the tick counter rollover, retry once and wait strictly over 2 s.
    Watch watch;
    PlayerStatePayload host{};
    float x = 0;
    for (unsigned i = 0; i <= 41; ++i) {
        const uint32_t now = 0xffffff00u + i * 50;
        host.posX = i * 0.1f;
        const float before = x;
        if (i % 10 == 0) x = host.posX;
        const auto result = watch.Observe(now, now, host, {true, before, 0}, x, 0, 10);
        assert(result == (i == 18 ? Action::Wake : i == 41 ? Action::Fallback : Action::None));
    }

    // Pinned against a car even with the collision wait flag clear.
    // The recovery placement itself must not buy a second retry or
    // postpone the original deadline. Real steps after it still count.
    assert(!Watch::NeedsReposition(0.65f, 0));
    assert(Watch::NeedsReposition(-0.5f, 0.5f));
    for (bool freed : {false, true}) {
        watch.Reset();
        x = 0;
        for (unsigned t = 0; t <= 2050; t += 50) {
            host.posX = t * 0.004f;
            if (freed && t > 900) x += 0.07f;
            const auto result = watch.Observe(t, t, host, {true, x, 0}, x, 0, 5);
            if (t == 900) {
                assert(result == Action::Wake && Watch::NeedsReposition(host.posX - x, 0));
                x = host.posX;
                watch.Rebase(x, 0);
            } else {
                assert(result == (!freed && t == 2050 ? Action::Fallback : Action::None));
            }
        }
    }

    // Working on foot, including slow progress after the retry, with 20 Hz
    // snapshots and intervening render ticks. No task restart loop.
    for (bool delayed : {false, true}) {
        watch.Reset();
        float y = 0;
        for (unsigned t = 0; t < 5000; t += 25) {
            host.posY = (t / 50) * 0.08f;
            if (!delayed || t > 950) y += 0.02f;
            const auto result = watch.Observe(t, t - t % 50, host, {true, 0, y}, 0, y, 15);
            assert(result == (delayed && t == 900 ? Action::Wake : Action::None));
        }
    }

    // Never blame the player for an idle goal, a missing snapshot, a world
    // pause, a mission warp, a distant replica, or a different task.
    for (auto flag : {PF_NONE, PF_IN_VEHICLE, PF_IN_CUTSCENE, PF_DEAD, PF_RAGDOLL, PF_JUMPING,
                      PF_CLIMBING, PF_IN_COVER, PF_MELEE, PF_AIMING, PF_SHOOTING, PF_RELOADING}) {
        watch.Reset();
        host.flags = flag;
        for (unsigned t = 0; t < 4000; t += 50) {
            host.posX = flag == PF_NONE ? 0 : t * 0.003f;
            assert(watch.Observe(t, t, host, {true, 0, 0}, 0, 0, 5) == Action::None);
        }
    }
    for (int interruption = 0; interruption < 6; ++interruption) {
        watch.Reset();
        host = {};
        for (unsigned t = 0; t <= 2600; t += 50) {
            const bool mid = t == 1500;
            if (mid && interruption == 0) watch.Reset(); // parked and respawned
            if (interruption == 1 && t >= 1500 && t < 2000) continue;
            host.posX += mid && interruption == 2 ? 20.0f : 0.1f;
            const auto received = mid && interruption == 3 ? t - 400 : t;
            const float distance = mid && interruption == 4 ? 100 : 5;
            const bool moving = !(mid && interruption == 5);
            assert(watch.Observe(t, received, host, {moving, 0, 0}, 0, 0, distance) != Action::Fallback);
        }
    }
}
