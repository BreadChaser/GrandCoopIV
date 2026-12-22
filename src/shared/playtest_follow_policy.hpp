#pragma once

#include <cmath>
#include <cstddef>
#include <deque>

namespace gciv::policy {

// Playtest-only: tail somebody on foot. The follower walks the exact path the target took, so he
// never needs a route of his own, and stays far enough behind not to be noticed.
struct PlaytestFollow {
    static constexpr float kStep = 1.5f;       // a new path point each time the target moved this far
    static constexpr float kKeepBehind = 14.0f;
    static constexpr float kRunBeyond = 22.0f;
    static constexpr float kReached = 1.2f;
    static constexpr float kLost = 32.0f;      // stuck or a late start: put him back on the path

    enum class Move { Stand, Walk, Run };
    struct Point { float x, y, z; };

    std::deque<Point> path;

    static float Dist(const Point& a, const Point& b) { return std::hypot(a.x - b.x, a.y - b.y); }

    // Metres along the path from the follower to the target.
    float Behind(const Point& me) const {
        float sum = 0;
        const Point* last = &me;
        for (const Point& p : path) { sum += Dist(*last, p); last = &p; }
        return sum;
    }

    // Lost him: the path point about kKeepBehind behind the target (or the path's start).
    bool CatchUp(const Point& me, Point& to) {
        if (path.empty() || Behind(me) <= kLost) return false;
        const auto length = [this] {
            float sum = 0;
            for (size_t i = 1; i < path.size(); ++i) sum += Dist(path[i - 1], path[i]);
            return sum;
        };
        if (length() < kKeepBehind) return false; // only his own spot is known yet: do not land on him
        while (path.size() > 1 && length() > kKeepBehind) path.pop_front();
        to = path.front();
        return true;
    }

    Move Update(const Point& me, const Point& target, Point& go) {
        if (path.empty() || Dist(path.back(), target) >= kStep) path.push_back(target);
        while (path.size() > 1 && Dist(me, path.front()) <= kReached) path.pop_front();
        go = path.front();
        const float behind = Behind(me);
        if (behind <= kKeepBehind) return Move::Stand;
        return behind > kRunBeyond ? Move::Run : Move::Walk;
    }
};

} // namespace gciv::policy
