#include "shared/first_person_policy.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

using P = gciv::policy::FirstPersonPolicy;
using A = P::Action;

static bool Near(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

static P::SuspendSignals ReadySignals() {
    P::SuspendSignals s{};
    s.enabled      = true;
    s.connected    = true;
    s.pedValid     = true;
    s.gameCamValid = true;
    return s;
}

static void TestSuspendAndResumeMatrix() {
    // Default signals are off -> inactive.
    P::SuspendSignals def{};
    assert(!P::ShouldRun(def));
    assert(P::Evaluate(def, false) == A::Inactive);
    assert(P::Evaluate(def, true) == A::ReleaseRestoreGameCam);

    // Ready state activates and stays updating.
    const auto ready = ReadySignals();
    assert(P::ShouldRun(ready));
    assert(P::Evaluate(ready, false) == A::Update);
    assert(P::Evaluate(ready, true) == A::Update);

    // Conditions that suspend AND restore normal gameplay camera.
    auto checkRestore = [&](auto mutator) {
        auto s = ready;
        mutator(s);
        assert(!P::ShouldRun(s));
        assert(P::Evaluate(s, false) == A::Inactive);
        assert(P::Evaluate(s, true) == A::ReleaseRestoreGameCam);
    };
    checkRestore([](auto& s) { s.enabled = false; });
    checkRestore([](auto& s) { s.connected = false; });
    checkRestore([](auto& s) { s.pedValid = false; });
    checkRestore([](auto& s) { s.gameCamValid = false; });
    checkRestore([](auto& s) { s.regrouping = true; });
    checkRestore([](auto& s) { s.phoneActive = true; });
    checkRestore([](auto& s) { s.pauseMenuActive = true; });
    checkRestore([](auto& s) { s.screenFaded = true; });
    checkRestore([](auto& s) { s.deadOrArrested = true; });
    checkRestore([](auto& s) { s.ragdoll = true; });
    checkRestore([](auto& s) { s.charStudioOpen = true; });
    checkRestore([](auto& s) { s.playerControlOff = true; });
    checkRestore([](auto& s) { s.zoomedScope = true; });

    // Conditions that suspend AND preserve the active script camera branch.
    auto checkPreserve = [&](auto mutator) {
        auto s = ready;
        mutator(s);
        assert(!P::ShouldRun(s));
        assert(P::Evaluate(s, false) == A::Inactive);
        assert(P::Evaluate(s, true) == A::ReleasePreserveScriptCam);
    };
    checkPreserve([](auto& s) { s.cutsceneActive = true; });
    checkPreserve([](auto& s) { s.coopScriptCamActive = true; });
    checkPreserve([](auto& s) { s.foreignScriptCam = true; });
    checkPreserve([](auto& s) { s.loadscreen = true; });

    // Resumes cleanly as soon as the blocker clears.
    assert(P::Evaluate(ready, false) == A::Update);
}

static void TestFovAndScopeDetection() {
    assert(Near(P::ComputeFov(false, 45.0f), P::kOnFootFov));
    assert(Near(P::ComputeFov(true, 45.0f), P::kInVehicleFov));

    // Normal firearm ADS narrows FOV smoothly, high-speed driving widens it slightly.
    const float adsFov = P::ComputeFov(false, 36.0f);
    assert(adsFov < P::kOnFootFov && adsFov >= P::kMinFov);
    const float fastCarFov = P::ComputeFov(true, 55.0f);
    assert(fastCarFov > P::kInVehicleFov && fastCarFov <= P::kMaxFov);

    // Invalid FOV falls back to defaults.
    assert(Near(P::ComputeFov(false, 0.0f), P::kOnFootFov));
    assert(Near(P::ComputeFov(true, std::numeric_limits<float>::quiet_NaN()), P::kInVehicleFov));

    // Sniper/telescope zoom threshold.
    assert(P::IsZoomedScopeFov(12.0f));
    assert(P::IsZoomedScopeFov(29.5f));
    assert(!P::IsZoomedScopeFov(30.0f));
    assert(!P::IsZoomedScopeFov(45.0f));
    assert(!P::IsZoomedScopeFov(0.0f));
    assert(!P::IsZoomedScopeFov(std::numeric_limits<float>::quiet_NaN()));
}

static void TestPoseComputation() {
    P::PoseInput in{};
    in.pedX = 100.0f; in.pedY = 200.0f; in.pedZ = 10.0f;
    in.headX = 100.1f; in.headY = 200.2f; in.headZ = 10.66f;
    in.headBoneValid = true;
    in.rotX = -65.0f; // looking steeply down
    in.rotY = 2.0f;
    in.rotZ = 0.0f;   // facing +Y (north)
    in.gameFov = 45.0f;

    P::CameraPose pose{};
    assert(P::ComputePose(in, pose));
    // Horizontal forward offset moves +Y without dipping Z into the chin.
    assert(Near(pose.posX, in.headX));
    assert(Near(pose.posY, in.headY + P::kOnFootForwardOffset));
    assert(Near(pose.posZ, in.headZ + P::kOnFootEyeUpOffset));
    assert(Near(pose.rotX, -65.0f));
    assert(Near(pose.rotY, 2.0f));
    assert(Near(pose.rotZ, 0.0f));
    assert(Near(pose.nearClip, P::kOnFootNearClip));

    // Facing west (+90 deg yaw) offsets toward -X.
    in.rotZ = 90.0f;
    in.inVehicle = true;
    assert(P::ComputePose(in, pose));
    assert(Near(pose.posX, in.headX - P::kInVehicleForwardOffset));
    assert(Near(pose.posY, in.headY));
    assert(Near(pose.posZ, in.headZ + P::kInVehicleEyeUpOffset));
    assert(Near(pose.nearClip, P::kInVehicleNearClip));

    // Invalid/stale head bone far from ped falls back cleanly to ped origin + eye height.
    in.inVehicle = false;
    in.ducking = true;
    in.headX = 0.0f; in.headY = 0.0f; in.headZ = 0.0f;
    in.rotZ = 0.0f;
    assert(P::ComputePose(in, pose));
    assert(Near(pose.posX, in.pedX));
    assert(Near(pose.posY, in.pedY + P::kOnFootForwardOffset));
    assert(Near(pose.posZ, in.pedZ + P::kFallbackDuckingHeadZ + P::kOnFootEyeUpOffset));

    // Pitch and roll clamp safely; non-finite values are rejected.
    in.rotX = 120.0f;
    in.rotY = -90.0f;
    assert(P::ComputePose(in, pose));
    assert(Near(pose.rotX, P::kMaxPitchDeg));
    assert(Near(pose.rotY, -P::kMaxRollDeg));

    in.rotZ = std::numeric_limits<float>::infinity();
    assert(!P::ComputePose(in, pose));
}

int main() {
    TestSuspendAndResumeMatrix();
    TestFovAndScopeDetection();
    TestPoseComputation();
    std::printf("test_first_person_policy: ALL PASS\n");
    return 0;
}
