#pragma once

#include "iv_natives.hpp"
#include "../shared/swap_footing_policy.hpp"

#include <cmath>
#include <cstdint>

namespace gciv {

// Partner: stands him on the new floor after a building around him was replaced (SwapFootingPolicy).
class SwapFooting {
public:
    void OnSwap(uint32_t nowMs, float x, float y) {
        sinceMs_ = nowMs;
        x_ = x;
        y_ = y;
        active_ = true;
    }

    void Tick(uint32_t nowMs, float x, float y, float z) {
        using P = policy::SwapFootingPolicy;
        if (!active_ || nowMs - triedMs_ < 500u) return;
        triedMs_ = nowMs;
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (!P::Watch(sinceMs_, nowMs, std::hypot(x - x_, y - y_))) { active_ = false; return; }
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me) || iv::IsCharInAnyCar(me)) return;
        float floorZ = 0;
        if (!iv::GetGroundZFor3dCoord(x, y, z + P::kProbeAboveM, &floorZ) || !P::Buried(z, floorZ)) return;
        iv::SetCharCoordinates(me, x, y, floorZ);
        GCIV_LOG("SwapFooting: the new floor is %.1f m above his feet, stood him on it", floorZ - (z - 1.0f));
    }

private:
    uint32_t sinceMs_ = 0, triedMs_ = 0;
    float x_ = 0, y_ = 0;
    bool active_ = false;
};

} // namespace gciv
