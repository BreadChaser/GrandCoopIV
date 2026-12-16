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
        return cosAngle < std::cos(kRetaskDeg * 3.14159265f / 180.0f) && sinceMs >= 200;
    }
};

} // namespace gciv::policy
