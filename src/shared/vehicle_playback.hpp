#pragma once

#include "sync_policies.hpp"

namespace gciv::policy {

struct VehicleMotion {
    float posX = 0, posY = 0, posZ = 0;
    float velX = 0, velY = 0, velZ = 0;
    float steer = 0;

    // Keep the old 150 ms travel bound. For a longer outage ease the speed
    // to zero instead of continuing to drive into a fixed position target.
    static constexpr float maxCoastSec = 0.2f;

    static void Blend(const VehicleMotion& a, const VehicleMotion& b, float alpha,
                      float extrapSec, VehicleMotion& out) {
        const float t = std::clamp(extrapSec, 0.f, maxCoastSec);
        const float fade = std::max(0.f, t - 0.1f) * 10.f;
        const float travel = t - 0.05f * fade * fade;
        const auto mix = [alpha](float x, float y) { return x + (y - x) * alpha; };
        out.posX = mix(a.posX, b.posX) + b.velX * travel;
        out.posY = mix(a.posY, b.posY) + b.velY * travel;
        out.posZ = mix(a.posZ, b.posZ) + b.velZ * travel;
        out.velX = mix(a.velX, b.velX) * (1.f - fade);
        out.velY = mix(a.velY, b.velY) * (1.f - fade);
        out.velZ = mix(a.velZ, b.velZ) * (1.f - fade);
        out.steer = mix(a.steer, b.steer) * (1.f - fade);
    }
};

} // namespace gciv::policy
