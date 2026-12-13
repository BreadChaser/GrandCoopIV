#include "../src/shared/vehicle_playback.hpp"

#include <cassert>
#include <cmath>

using gciv::policy::SnapshotRing;
using gciv::policy::VehicleMotion;
using gciv::policy::VehicleWheelDrivePolicy;

static void Near(float actual, float expected) {
    assert(std::fabs(actual - expected) < 0.0001f);
}

static VehicleMotion Render(const SnapshotRing<VehicleMotion>& ring, uint32_t now) {
    VehicleMotion a, b, target;
    float blend, extra;
    assert(ring.Sample(now, a, b, blend, extra));
    VehicleMotion::Blend(a, b, blend, extra, target);
    return target;
}

static void TestCoast(float speed) {
    SnapshotRing<VehicleMotion> ring;
    ring.maxExtrapSec = VehicleMotion::maxCoastSec;
    VehicleMotion m;
    m.velY = speed;
    m.steer = 0.5f;
    const uint32_t start = 0xffffffc0u;
    ring.Push(m, start);
    const auto t = start + ring.renderDelayMs;
    Near(Render(ring, t + 100).velY, speed);
    Near(Render(ring, t + 150).velY, speed * 0.5f);
    Near(Render(ring, t + 150).steer, 0.25f);
    Near(Render(ring, t + 200).velY, 0.f);
    Near(Render(ring, t + 200).posY, 0.15f * speed);
    Near(Render(ring, t + 3000).posY, 0.15f * speed);
    Near(Render(ring, t + 3000).steer, 0.f);
    float prev = 0;
    for (unsigned i = 1; i <= 500; ++i) {
        const auto pos = Render(ring, t + i).posY;
        assert((pos - prev) * speed >= -0.00001f);
        prev = pos;
    }
}

int main() {
    TestCoast(20.f);
    TestCoast(-6.f);
    SnapshotRing<VehicleMotion> ring;
    VehicleMotion a, b;
    a.velY = 8.f;
    a.steer = -0.3f;
    b.posY = 0.2f;
    b.steer = 0.3f;
    ring.Push(a, 100);
    ring.Push(b, 150);
    const auto middle = Render(ring, 125 + ring.renderDelayMs);
    Near(middle.velY, 4.f);
    Near(middle.posY, 0.1f);
    Near(middle.steer, 0.f);
    Near(Render(ring, 150 + ring.renderDelayMs).velY, 0.f);
    for (int speed = 1; speed <= 55; ++speed) {
        for (int i = -25; i <= 25; ++i) {
            const float error = i * 0.1f;
            const auto forward = VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(speed, error);
            const auto reverse = VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(-speed, -error);
            assert(forward > 0.f && forward <= 55.f);
            Near(reverse, -forward);
        }
    }
}
