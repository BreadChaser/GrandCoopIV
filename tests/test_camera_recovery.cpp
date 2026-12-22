#include "shared/cutscene_policy.hpp"
#include "shared/scripted_camera_policy.hpp"

#include <cassert>

using gciv::policy::CutsceneStagePolicy;
using gciv::policy::ScriptedCameraPolicy;

static void NewStartReplacesStandbyPreload() {
    using Stage = CutsceneStagePolicy;
    const int standby = Stage::NextStageAfterClear(false, false);
    assert(standby == 5);
    assert(!Stage::ShouldQueueReplacement(standby, false));
    // STOP A and preload B arrive before the next standby tick. A newer
    // START C must overwrite B in place, including when C is a retry of A.
    assert(Stage::CanAcceptPreload(true, true, standby));
    assert(Stage::ShouldQueueReplacement(standby, true));
    assert(Stage::NextStageAfterClear(true, true) == 7);
}

static void LostStopDuringShortTransition() {
    using Camera = ScriptedCameraPolicy;
    gciv::MissionCameraPayload sample{};
    sample.active = 1;
    sample.fov = 60.0f;
    sample.posX = 10.0f;
    assert(Camera::IsValid(sample));
    for (auto scene : {Camera::BlockDuringScene(true, false),
                       Camera::BlockDuringScene(false, true)}) {
        auto pose = sample;
        assert(Camera::KeepPose(pose, 20, false));
        assert(!Camera::KeepPose(pose, 50, scene.blocksPlayback));
        assert(Camera::IsValid(pose));
        // The partner is still in range and the last pose is only 100 ms old.
        assert(!Camera::KeepPose(pose, 100, false));
        assert(!Camera::CanView(pose, 100, 10, 0, 0, false, false));
        // Host at the gun shop shelf (interior 7): only a Partner inside it can see it.
        gciv::MissionCameraPayload screen{};
        screen.posX = 10.6f; screen.posY = 20.0f; screen.posZ = 5.3f;
        assert(Camera::IsDeviceCloseUp(screen, true, 10, 20, 5));   // the police computer, 0.7 m away
        assert(!Camera::IsDeviceCloseUp(screen, false, 10, 20, 5)); // on foot: a scene of the mission
        assert(!Camera::IsDeviceCloseUp(screen, true, 14, 20, 5));  // the car seen from outside
        assert(!Camera::CanDrawRoom(7, 0, Camera::Indoors));
        assert(Camera::CanDrawRoom(7, 7, Camera::Indoors));
        assert(!Camera::CanDrawRoom(0, 0, Camera::Indoors)); // his building is not loaded here
        assert(Camera::CanDrawRoom(0, 0, Camera::Outdoors));
        assert(Camera::CanDrawRoom(7, 0, Camera::Outdoors)); // street beside the building
        assert(!Camera::CanDrawRoom(7, 0, 0));               // an older Host does not say
        pose = sample;
        assert(Camera::KeepPose(pose, Camera::ExpiryMs - 1, false));
        assert(!Camera::KeepPose(pose, Camera::ExpiryMs, false));
        assert(!Camera::KeepPose(pose, 0, false));
    }
}

int main() {
    assert(CutsceneStagePolicy::SyncPlaybackWeather(true, false, 1, 0));
    assert(!CutsceneStagePolicy::SyncPlaybackWeather(false, false, 1, 0));
    assert(!CutsceneStagePolicy::SyncPlaybackWeather(true, true, 1, 0));
    assert(!CutsceneStagePolicy::SyncPlaybackWeather(true, false, 1, 1));
    assert(!CutsceneStagePolicy::SyncPlaybackWeather(true, false, 1, 255));
    NewStartReplacesStandbyPreload();
    LostStopDuringShortTransition();
}
