#pragma once

#include <cmath>
#include <cstddef>
#include <vector>

namespace gciv::policy {

// Shops, cafes and clubs have a script of their own that also runs on the Partner, so an attendant exists
// twice at one counter: his own and the copy of the Host's, with different looks.
struct PlaceDoublePolicy {
    static constexpr float kSameSpotM = 1.5f;
    static constexpr float kSameFloorM = 1.2f;

    struct Spot { float x, y, z; };

    static bool SameSpot(const Spot& a, const Spot& b) {
        return std::hypot(a.x - b.x, a.y - b.y) < kSameSpotM && std::fabs(a.z - b.z) < kSameFloorM;
    }

    // For each own ped the index of the Host's ped it doubles, or -1. One each: two waiters are two people.
    static std::vector<int> Pair(const std::vector<Spot>& own, const std::vector<Spot>& hosts) {
        std::vector<int> out(own.size(), -1);
        std::vector<bool> taken(hosts.size(), false);
        for (;;) {
            float best = 1e9f;
            size_t bo = 0, bh = 0;
            for (size_t o = 0; o < own.size(); ++o) {
                if (out[o] >= 0) continue;
                for (size_t h = 0; h < hosts.size(); ++h) {
                    if (taken[h] || !SameSpot(own[o], hosts[h])) continue;
                    const float d = std::hypot(own[o].x - hosts[h].x, own[o].y - hosts[h].y);
                    if (d < best) { best = d; bo = o; bh = h; }
                }
            }
            if (best > 1e8f) return out;
            out[bo] = static_cast<int>(bh);
            taken[bh] = true;
        }
    }
};

} // namespace gciv::policy
