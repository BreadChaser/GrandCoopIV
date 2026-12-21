#pragma once

#include <algorithm>
#include <cmath>

namespace gciv::policy {

// Keeps a running copy of a remote player with the real one without teleporting it. Live: a
// sprinting Partner jumped forward on the Host's screen every few seconds, because the copy's
// sprint fell 7.5 m behind and was then snapped. Now its stride speeds up or slows down a little
// to close the gap, and only a far-off copy is moved.
struct RemoteCatchupPolicy {
    static constexpr float kStandingSnapM = 7.5f;   // copy far from a standing player: it teleported
    static constexpr float kMovingSnapM = 14.0f;    // a moving copy catches up instead below this
    static constexpr float kMinMult = 0.85f;
    static constexpr float kMaxMult = 1.5f;
    static constexpr float kGainPerM = 0.15f;       // +15 % stride speed per metre behind
    static constexpr float kApplyStep = 0.04f;      // ignore smaller changes (native call per change)
    static constexpr float kRetaskDeg = 12.0f;      // re-aim the run when the course turns this much
    static constexpr unsigned kRetaskMs = 1100;     // and at least this often

    // Every new go-to order restarts the copy's turn and run-up from standing. So wait a moment to
    // see how fast the player is going, order that gait once, turn the copy ourselves, and let the
    // run-up finish before anything but a real turn may re-issue the order.
    static constexpr float kGaitKnownMps = 2.2f;
    static constexpr unsigned kStartWaitMs = 160;
    static constexpr unsigned kRunUpMs = 900;
    static constexpr float kRunUpRetaskDeg = 50.0f;
    static constexpr float kTurnDeg = 15.0f;        // turn the copy towards its course beyond this
    static constexpr float kTurnRate = 14.0f;       // per second, exponential

    static bool WaitForGait(bool noTask, float speed, float distance, unsigned sinceStartMs) {
        return noTask && speed < kGaitKnownMps && distance < 1.0f && sinceStartMs < kStartWaitMs;
    }

    // 2 walk, 3 run, 4 sprint. A runner is still speeding up during the run-up, so 3 and 4 do not
    // replace each other then; the stride multiplier covers the difference.
    static unsigned Gait(bool sprinting, bool running, float speed, float distance,
                         unsigned current, unsigned sinceOrderMs) {
        const unsigned want = sprinting || speed > 4.6f || distance > 4.2f ? 4u
                            : running || speed > 2.2f || distance > 2.0f   ? 3u : 2u;
        if (current >= 3u && want >= 3u && sinceOrderMs < kRunUpMs) return current;
        return want;
    }

    // The game gives an ordered ped about a second to reach running speed, and its walk never quite
    // matches. So the order only animates it; it moves at the player's speed plus a pull towards the
    // player's place. All the time: switching this on and off made the walk stutter.
    static constexpr float kCarryMinMps = 1.0f;
    static constexpr float kCarryPull = 3.0f;       // m/s per metre of error
    static constexpr float kCarryPullMax = 3.0f;
    static bool CarryVelocity(float velX, float velY, float errX, float errY, float& outX, float& outY) {
        const float speed = std::hypot(velX, velY), err = std::hypot(errX, errY);
        if (speed < kCarryMinMps) return false;
        const float pull = err > 0.01f ? std::min(kCarryPull * err, kCarryPullMax) / err : 0.0f;
        outX = velX + errX * pull;
        outY = velY + errY * pull;
        return true;
    }

    // Player stopped with the copy a step or so off: slide it the rest of the way while its stop
    // animation plays. Ordered to walk there, it turned round and walked back after every sprint.
    // Only for a moment: a copy blocked by a car or a wall otherwise kept shoving until it fell over.
    static constexpr unsigned kSettleMs = 900;
    static constexpr float kSettleMinM = 0.12f;
    static constexpr float kSettleMaxM = 1.6f;
    static constexpr float kSettleGain = 5.0f;
    static constexpr float kSettleMaxMps = 2.5f;
    static bool Stopped(float speed) { return speed <= 0.35f; }
    static bool Settles(float speed, float distance, unsigned sinceStopMs) {
        return Stopped(speed) && distance <= kSettleMaxM && sinceStopMs < kSettleMs;
    }
    static bool SettleVelocity(float speed, float errX, float errY, unsigned sinceStopMs, float& outX, float& outY) {
        const float err = std::hypot(errX, errY);
        if (!Settles(speed, err, sinceStopMs) || err < kSettleMinM) return false;
        const float v = std::min(kSettleGain * err, kSettleMaxMps) / err;
        outX = errX * v;
        outY = errY * v;
        return true;
    }

    static float SnapDistance(float speed) { return speed > 1.0f ? kMovingSnapM : kStandingSnapM; }

    // Error along the direction of travel: > 0 when the copy is behind.
    static float AlongError(float copyX, float copyY, float targetX, float targetY, float velX, float velY) {
        const float v = std::hypot(velX, velY);
        if (v < 0.01f) return 0.0f;
        return ((targetX - copyX) * velX + (targetY - copyY) * velY) / v;
    }

    static float SpeedMultiplier(float alongError, float speed) {
        if (speed < 1.0f) return 1.0f;
        return std::clamp(1.0f + kGainPerM * alongError, kMinMult, kMaxMult);
    }

    static bool ShouldApply(float applied, float wanted) { return std::fabs(applied - wanted) >= kApplyStep; }

    // Re-issue the go-to task only when the mode changes, the course turns, or it is due; a moving
    // goal 1.1 s ahead otherwise restarted the run every 350 ms while sprinting.
    static bool NeedsRetask(bool noTask, bool modeChanged, unsigned sinceMs, float oldDirX, float oldDirY,
                            float newDirX, float newDirY) {
        if (noTask || modeChanged || sinceMs >= kRetaskMs) return true;
        const float a = std::hypot(oldDirX, oldDirY), b = std::hypot(newDirX, newDirY);
        if (a < 0.5f || b < 0.5f) return sinceMs >= 350;
        const float cosAngle = (oldDirX * newDirX + oldDirY * newDirY) / (a * b);
        const float limit = sinceMs < kRunUpMs ? kRunUpRetaskDeg : kRetaskDeg;
        return cosAngle < std::cos(limit * 3.14159265f / 180.0f) && sinceMs >= 200;
    }
};

} // namespace gciv::policy
