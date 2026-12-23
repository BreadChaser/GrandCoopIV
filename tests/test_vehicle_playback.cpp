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
    Near(Render(ring, t + 200).velY, 0.f);
    Near(Render(ring, t + 200).posY, 0.15f * speed);
    Near(Render(ring, t + 3000).posY, 0.15f * speed);
    Near(Render(ring, t + 3000).steer, 0.5f);
    float prev = 0;
    for (unsigned i = 1; i <= 500; ++i) {
        const auto pos = Render(ring, t + i).posY;
        assert((pos - prev) * speed >= -0.00001f);
        prev = pos;
    }
}

static void TestClock() {
    gciv::policy::VehicleTimeline clock;
    SnapshotRing<VehicleMotion> ring;
    VehicleMotion car;
    const auto push = [&](uint32_t source, uint32_t stamp, uint32_t now) {
        const auto local = clock.Map(source, stamp, now, ring);
        ring.Push(car, local);
        return local;
    };
    // Different clock origins, 32-bit wrap and two deliveries on one frame.
    assert(push(2, 0xfffffff0u, 1000) == 1000);
    assert(push(2, 34, 1090) == 1051);
    assert(push(2, 84, 1090) == 1101);
    assert(ring.Size() == 3);
    assert(push(3, 123, 1150) == 1150);
    assert(ring.Size() == 1);
    assert(push(3, 723, 1750) == 1750);
    assert(ring.Size() == 1);
    ring.Clear();
    assert(push(3, 773, 1875) == 1875);

    ring.Clear();
    car.velX = 15;
    for (uint32_t n = 0; n < 100; ++n) {
        car.posX = n * 0.75f;
        const uint32_t now = 2000 + n * 50;
        const auto mapped = push(3, n * 50, now + ((n % 2) ? 40 : 0));
        // A smooth 15 m/s drive must not inherit alternating 90/10 ms delivery intervals.
        if (n > 0) {
            const auto end = mapped + ring.renderDelayMs;
            const auto dx = Render(ring, end).posX - Render(ring, end - 10).posX;
            assert(dx > 0.14f && dx < 0.16f);
        }
    }
}

static void TestTurn(float speed, int fps) {
    const float dt = 1.f / fps;
    Near(VehicleMotion::RotationBlend(0.9f, dt, true), 1.f); // a bike takes the pose at once
    assert(!VehicleMotion::Leans(0, 0, 0.7071f, 0.7071f) && VehicleMotion::Leans(0, 0.342f, 0, 0.94f)); // yaw; 40 degrees over
    Near(VehicleMotion::RotationBlend(-1.f, dt), VehicleMotion::RotationBlend(1.f, dt));
    Near(VehicleMotion::RotationBlend(0.7071f, dt), 1.f - std::exp(-14.f * dt));
    float x = 0, y = 0, yaw = 0;
    // Constant 0.4 rad/s turn, matching the 20 Hz circular driving replay.
    for (int i = 0; i < 6 * fps; ++i) {
        const float angle = 0.4f * i * dt;
        const float dx = (std::cos(angle) - 1.f) * speed / 0.4f - x;
        const float dy = std::sin(angle) * speed / 0.4f - y;
        const float along = -std::sin(yaw) * dx + std::cos(yaw) * dy;
        const float command = VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(
            speed * std::cos(angle - yaw), along);
        assert(std::hypot(dx, dy) < 0.07f * std::fabs(speed));
        yaw += (angle - yaw) * VehicleMotion::RotationBlend(std::cos((angle - yaw) * 0.5f), dt);
        x -= std::sin(yaw) * command * dt;
        y += std::cos(yaw) * command * dt;
    }
}

static void TestRecovery() {
    for (int fps : {30, 60, 120}) {
        const float dt = 1.f / fps;
        for (float rate : {10.f, 16.f}) {
            for (float start : {-6.f, 6.f}) {
                float error = start;
                for (int frame = 0; frame < fps; ++frame) {
                    const float step = error * VehicleMotion::PositionBlend(std::fabs(error), dt, rate);
                    assert(std::fabs(step) <= 8.f * dt + 1e-5f);
                    error -= step;
                    assert(error * start >= 0.f);
                }
                assert(std::fabs(error) < 0.05f);
            }
            Near(VehicleMotion::PositionBlend(0.f, dt, rate), 1.f - std::exp(-rate * dt));
            for (float slide : {-20.f, 20.f}) {
                float lag = 0.f;
                for (int frame = 0; frame < fps * 2; ++frame) {
                    lag += slide * dt;
                    lag *= 1.f - VehicleMotion::PositionBlend(std::fabs(lag), dt, rate, slide);
                }
                assert(std::fabs(lag) < 2.f);
            }
        }
    }
}

static void TestGrounded() {
    using P = VehicleWheelDrivePolicy;
    // Small vertical error: keep the car's own Z so it rests on its suspension.
    Near(P::ReplicaZ(10.f, 10.9f, true, 0.016f), 10.f);
    Near(P::ReplicaZ(10.f, 9.2f, true, 0.016f), 10.f);
    assert(!P::NeedsGroundSnap(10.f, 11.4f));
    // Large error: take the driver's Z, then the caller grounds the car.
    Near(P::ReplicaZ(10.f, 12.f, true, 0.016f), 12.f);
    // Regression: a replica that left the road hovered up to 1.4 m above it for the whole drive.
    float z = 11.3f;
    for (int i = 0; i < 30; ++i) z = P::ReplicaZ(z, 10.f, false, 0.016f);
    assert(z < 10.11f && z >= 10.f);
    Near(P::ReplicaZ(10.04f, 10.f, false, 0.016f), 10.04f); // close enough: the springs do the rest
    assert(P::NeedsGroundSnap(10.f, 8.f));
    // A Z offset the suspension cannot close must not pin the car in slide
    // correction (position write every frame); keep wheel drive.
    assert(P::ShouldUseVelocityDrive(15.f, 15.f, 1.f, 0.1f, 1.0f));
    assert(!P::ShouldUseVelocityDrive(15.f, 15.f, 1.f, 0.1f, 2.0f));
}

void TestDoors() {
    using P = gciv::policy::DoorReconcilePolicy;
    P d;
    assert(d.Due(5000) && !d.Due(5400) && d.Due(5500));
    // Driving: a door left open by the copy's own get-in is shut on the third check.
    assert(!d.Check(0x2, 0, 10.f, true).shut && !d.Check(0x2, 0, 10.f, true).shut);
    assert(d.Check(0x2, 0, 10.f, true).shut == 0x2);
    // Parked (faustin2 drop-off): front right open here, rear left open on the real car.
    assert(!d.Check(0x2, 0x4, 0.f, true).open);
    assert(d.Check(0x2, 0x4, 0.f, true).open == 0x4);
    for (int i = 0; i < 3; ++i) assert(!d.Check(0x6, 0x4, 0.f, true).shut);
    assert(d.Check(0x6, 0x4, 0.f, true).shut == 0x2);
    // Somebody getting in: his door is open for about two seconds only.
    P e;
    for (int i = 0; i < 5; ++i) assert(!e.Check(0x1, 0, 0.f, true).shut);
    e.Check(0, 0, 0.f, true);
    assert(!e.Check(0x1, 0, 0.f, true).shut);
    // Real doors unknown (Partner's car on the Host): never touched while parked.
    P h;
    for (int i = 0; i < 9; ++i) assert(!h.Check(0x1, 0, 0.f, false).shut);
    h.Check(0x1, 0, 9.f, false); h.Check(0x1, 0, 9.f, false);
    assert(h.Check(0x1, 0, 9.f, false).shut == 0x1);
    // Rear right open on the real car, held shut here by the car beside it: opened and falling shut again.
    P f;
    int opened = 0;
    for (int i = 0; i < 200; ++i) opened += f.Check(i % 3 == 0 ? 0x8 : 0, 0x8, 0.f, true).open == 0x8;
    assert(opened == P::kTries);
    // Unknown real doors: parking with the door still open is no agreement.
    P s;
    int shut = 0;
    for (int i = 0; i < 400; ++i) shut += s.Check(0x1, 0, i / 20 % 2 ? 0.f : 9.f, false).shut;
    assert(shut == P::kTries);
    // The real door is shut and opened again: a new attempt.
    f.Check(0, 0, 0.f, true);
    f.Check(0, 0x8, 0.f, true);
    assert(f.Check(0, 0x8, 0.f, true).open == 0x8);
}

int main() {
    TestDoors();
    TestGrounded();
    TestRecovery();
    for (int fps : {30, 60, 120}) {
        TestTurn(12.f, fps);
        TestTurn(-6.f, fps);
    }
    TestClock();
    TestCoast(20.f);
    TestCoast(-6.f);
    SnapshotRing<VehicleMotion> ring;
    VehicleMotion a, b;
    a.velY = 8.f;
    a.steer = -0.3f;
    b.posY = 0.2f;
    b.steer = 0.3f;
    b.handbrake = b.hasPedals = true;
    ring.Push(a, 100);
    ring.Push(b, 150);
    const auto middle = Render(ring, 125 + ring.renderDelayMs);
    Near(middle.velY, 4.f);
    Near(middle.posY, 0.1f);
    Near(middle.steer, 0.f);
    // The handbrake comes on where the driver pulled it, not when the news arrives.
    assert(!Render(ring, 110 + ring.renderDelayMs).handbrake && Render(ring, 145 + ring.renderDelayMs).handbrake);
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
