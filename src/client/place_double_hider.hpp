#pragma once

#include "iv_natives.hpp"
#include "../shared/place_double_policy.hpp"

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gciv {

// Partner: hides his own script's attendant while the Host's stands in the same spot. Hidden, not deleted:
// the script still uses its ped. Shown again when the Host's one is gone.
class PlaceDoubleHider {
public:
    static constexpr uint32_t kEveryMs = 500;

    // keep: the players, their copies and every synced ped. hosts: copies of the Host's script peds on foot.
    void Tick(uint32_t nowMs, const std::unordered_set<iv::Ped>& keep, const std::vector<iv::Ped>& hosts) {
        using P = policy::PlaceDoublePolicy;
        if (nowMs - lastMs_ < kEveryMs) return;
        lastMs_ = nowMs;
        for (auto it = hidden_.begin(); it != hidden_.end();) {
            const bool gone = !iv::DoesCharExist(it->first);
            if (!gone && iv::DoesCharExist(it->second)) { ++it; continue; }
            if (!gone) Show(it->first);
            it = hidden_.erase(it);
        }
        std::vector<iv::Ped> own, free, all;
        std::vector<P::Spot> ownAt, freeAt;
        for (iv::Ped h : hosts) {
            bool taken = false;
            for (const auto& kv : hidden_) taken |= kv.second == h;
            if (!taken && iv::DoesCharExist(h)) { free.push_back(h); freeAt.push_back(At(h)); }
        }
        if (free.empty()) return;
        iv::GetAllPedHandles(all);
        for (iv::Ped p : all) {
            if (keep.count(p) || hidden_.count(p) || !iv::DoesCharExist(p) || IVHooks::Instance().IsPedAmbient(p) ||
                iv::IsCharDead(p) || iv::IsCharInAnyCar(p)) continue;
            own.push_back(p);
            ownAt.push_back(At(p));
        }
        const std::vector<int> pairs = P::Pair(ownAt, freeAt);
        for (size_t i = 0; i < own.size(); ++i) {
            if (pairs[i] < 0) continue;
            hidden_[own[i]] = free[static_cast<size_t>(pairs[i])];
            iv::SetCharVisible(own[i], false);
            iv::FreezeCharPosition(own[i], true); // without collision he would fall through the floor
            iv::SetCharCollision(own[i], false);
            GCIV_LOG("PlaceDouble: own ped %d hidden, the Host's stands there", own[i]);
        }
    }

    void Reset() {
        for (const auto& kv : hidden_) {
            if (iv::DoesCharExist(kv.first)) Show(kv.first);
        }
        hidden_.clear();
    }

private:
    static policy::PlaceDoublePolicy::Spot At(iv::Ped p) {
        policy::PlaceDoublePolicy::Spot s{};
        iv::GetCharCoordinates(p, &s.x, &s.y, &s.z);
        return s;
    }

    static void Show(iv::Ped p) {
        iv::SetCharCollision(p, true);
        iv::FreezeCharPosition(p, false);
        iv::SetCharVisible(p, true);
    }

    std::unordered_map<iv::Ped, iv::Ped> hidden_; // own ped -> the Host's
    uint32_t lastMs_ = 0;
};

} // namespace gciv
