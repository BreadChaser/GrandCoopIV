#pragma once

#include "sync_policies.hpp"

namespace gciv::policy {

struct ScriptedCameraPolicy {
    static constexpr uint32_t ExpiryMs = 550;
    static constexpr float ViewRange = 90.0f;

    struct SceneBlock {
        bool blocksPlayback;
        bool preservesNativeCamera;
    };

    static constexpr SceneBlock BlockDuringScene(bool namedScene, bool regrouping) {
        return {namedScene || regrouping, namedScene};
    }

    static bool IsValid(const MissionCameraPayload& pose) {
        return pose.active <= 1 && pose.episode <= 2 &&
               WireSanitizer::IsValidWorldPos(pose.posX, pose.posY, pose.posZ) &&
               std::fabs(pose.rotX) <= 360.0f && std::fabs(pose.rotY) <= 360.0f &&
               std::fabs(pose.rotZ) <= 360.0f &&
               (pose.active == 0 ? pose.fov == 0.0f : pose.fov >= 1.0f && pose.fov <= 150.0f);
    }

    // The police computer and the like: a camera a hand's breadth from a screen in the Host's own car. On the
    // Partner's copy of that car it ends up inside the dashboard, and the screen itself is only on the Host.
    static constexpr float DeviceRange = 1.3f;
    static bool IsDeviceCloseUp(const MissionCameraPayload& pose, bool hostInCar, float x, float y, float z) {
        const float dx = pose.posX - x, dy = pose.posY - y, dz = pose.posZ - z;
        return hostInCar && dx * dx + dy * dy + dz * dz < DeviceRange * DeviceRange;
    }

    static bool ShouldBroadcast(bool activityActive, bool namedScene, bool paused, bool hasDrawCam) {
        return activityActive && !namedScene && !paused && hasDrawCam;
    }

    // The host refreshes at 20 Hz. After a fade or scene boundary require a
    // fresh sample even if the unreliable stop was lost inside the expiry window.
    static bool KeepPose(MissionCameraPayload& pose, uint32_t age, bool blocked) {
        if (blocked || age >= ExpiryMs) pose = {};
        return pose.active != 0;
    }

    static bool CanView(const MissionCameraPayload& pose, uint32_t age,
                        float x, float y, float z, bool localScene, bool foreignCamera) {
        if (!pose.active || age >= ExpiryMs || localScene || foreignCamera) return false;
        const float dx = pose.posX - x;
        const float dy = pose.posY - y;
        const float dz = pose.posZ - z;
        return dx * dx + dy * dy + dz * dz <= ViewRange * ViewRange;
    }

    // The game fills a building with its rooms only for a player inside it: anyone else would see
    // black, so he keeps his own view. Interior bounds reach onto the street, so the Host says in
    // `reserved` whether his view is indoors; an older Host says nothing.
    static constexpr uint16_t Outdoors = 1, Indoors = 2;
    static bool CanDrawRoom(uint32_t interiorAtView, uint32_t myInterior, uint16_t where) {
        if (where == Indoors) return interiorAtView && interiorAtView == myInterior;
        return !interiorAtView || interiorAtView == myInterior || where == Outdoors;
    }
};

} // namespace gciv::policy
