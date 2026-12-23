#pragma once

#include "sync_policies.hpp"

namespace gciv::policy {

// Arrival times include network jitter and frame scheduling. Keep the spacing
// measured by the driver, steering the local clock slowly towards arrivals.
// Only differences from the same sender can be compared across machines.
struct VehicleTimeline {
    uint32_t sender = 0, sentMs = 0, localMs = 0;

    template<class Ring>
    uint32_t Map(uint32_t source, uint32_t stamp, uint32_t now, Ring& ring) {
        const int32_t step = TimeDiffMs(stamp, sentMs);
        const uint32_t predicted = localMs + (stamp - sentMs);
        const int32_t error = TimeDiffMs(now, predicted);
        if (!ring.HasSamples() || source != sender || step <= 0 || step > 500 ||
            error < -250 || error > 250) {
            ring.Clear();
            localMs = now;
        } else {
            const int32_t correction = std::clamp(error / 16, -1, 1);
            localMs = predicted + std::max(1 - step, correction);
        }
        sender = source;
        sentMs = stamp;
        return localMs;
    }
};

struct VehicleMotion {
    float posX = 0, posY = 0, posZ = 0;
    float velX = 0, velY = 0, velZ = 0;
    float steer = 0;
    // What the driver did at this moment, as it came over the wire (VehicleControls).
    float pedals = 0;
    bool hasPedals = false, lampsLit = false, handbrake = false;

    // Keep the old 150 ms travel bound. For a longer outage ease the speed
    // to zero instead of continuing to drive into a fixed position target.
    static constexpr float maxCoastSec = 0.2f;

    // On a bend the engine drives along the replica's nose. Even a small
    // persistent heading lag carries it outside the driver's curve. Track
    // small turns quickly, keeping the old easing for abrupt rotations.
    // More than about 6 degrees to a side (height of the right-hand vector).
    static bool Leans(float x, float y, float z, float w) { return std::fabs(2.f * (x * z - w * y)) > 0.1f; }

    static float RotationBlend(float quaternionDot, float dt, bool bike = false) {
        // The game rights a bike whose rider steers nothing, faster than any blend tilts it: a real one at
        // 40 degrees stayed upright here. The target is smoothed already, so a bike simply takes it.
        if (bike) return 1.f;
        // Absolute dot is cos(half the angle), independent of quaternion sign.
        const float close = std::clamp((std::fabs(quaternionDot) - 0.9945f) / 0.005f, 0.f, 1.f);
        return 1.f - std::exp(-(14.f + 42.f * close) * dt);
    }

    // Limit horizontal catch-up after an outage. Forward speed is applied by
    // the engine, but slides also need their sideways travel in this step.
    static float PositionBlend(float distance, float dt, float rate, float sidewaysSpeed = 0.f) {
        const float blend = 1.f - std::exp(-rate * dt);
        const float budget = (8.f + std::fabs(sidewaysSpeed)) * dt;
        return distance * blend > budget ? budget / distance : blend;
    }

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
        out.steer = mix(a.steer, b.steer); // a standing car keeps its wheels turned
        const VehicleMotion& now = alpha < 0.5f ? a : b;
        out.pedals = now.pedals;
        out.hasPedals = now.hasPedals;
        out.lampsLit = now.lampsLit;
        out.handbrake = now.handbrake;
    }
};

} // namespace gciv::policy
