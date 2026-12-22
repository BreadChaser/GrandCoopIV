#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "../shared/scripted_camera_policy.hpp"

namespace gciv {

class ScriptedCameraSync {
public:
    void OnRoleChanged(uint32_t host, uint32_t seq) {
        if (host == sourceHost_) return;
        sourceHost_ = host;
        if (sequence_.Accept(seq)) remotePose_ = {};
    }

    void OnPose(const MissionCameraPayload& pose, uint32_t sender, uint32_t host,
                uint32_t seq, uint32_t nowMs) {
        if (sender == 0 || sender != host || pose.episode != LocalEpisode() ||
            !policy::ScriptedCameraPolicy::IsValid(pose) || !sequence_.Accept(seq)) return;
        sourceHost_ = host;
        remotePose_ = pose;
        receivedMs_ = nowMs;
        poseChanged_ = true;
    }

    void Tick(uint32_t nowMs, NetClient& net, bool enabled, bool namedScene, bool regrouping,
              bool paused, bool bowling, iv::Camera ignoredLocalCam = 0) {
        if (!net.IsConnected()) return;
        if (net.GetHostPlayerId() != sourceHost_) {
            sourceHost_ = net.GetHostPlayerId();
            remotePose_ = {};
        }
        const auto scene = Policy::BlockDuringScene(namedScene, regrouping);
        if (net.IsHost()) {
            ReleaseCamera(scene.preservesNativeCamera);
            TickHost(nowMs, net, enabled, scene.blocksPlayback, paused, bowling, ignoredLocalCam);
        } else {
            broadcasting_ = hostView_ = false;
            TickPartner(nowMs, enabled, scene, paused, ignoredLocalCam);
        }
    }

    void ResetSession(bool preserveLocalCamera) {
        ReleaseCamera(preserveLocalCamera);
        *this = {};
    }

    // Host: a script (gun shop, mission) owns the view, in or out of a mission.
    bool HostScriptedView() const { return hostView_; }

    bool IsActive() const { return broadcasting_ || camera_ != 0; }

private:
    using Policy = policy::ScriptedCameraPolicy;

    static uint8_t LocalEpisode() {
        return static_cast<uint8_t>(IVHooks::Instance().GetCurrentEpisodeMemory());
    }

    static bool ScriptCameraBranchActive() {
        iv::Camera script = 0;
        iv::GetScriptCam(&script);
        return iv::DoesCamExist(script) && iv::IsCamActive(script) && iv::IsCamPropagating(script);
    }

    static iv::Camera ActiveDrawCamera() {
        iv::Camera draw = 0;
        iv::GetScriptDrawCam(&draw);
        return iv::DoesCamExist(draw) ? draw : 0;
    }

    void StopBroadcast(NetClient& net) {
        if (!broadcasting_) return;
        MissionCameraPayload stop{};
        stop.episode = LocalEpisode();
        net.SendUnreliable(MsgType::MissionCamera, stop);
        broadcasting_ = false;
        GCIV_LOG("Mission camera: host view ended");
    }

    void TickHost(uint32_t nowMs, NetClient& net, bool enabled, bool nativeScene, bool paused,
                  bool bowling, iv::Camera ignoredLocalCam) {
        const iv::Camera draw = (!nativeScene && !paused && ScriptCameraBranchActive())
                                    ? ActiveDrawCamera() : 0;
        const bool hasMissionCam = draw != 0 && draw != ignoredLocalCam;
        hostView_ = hasMissionCam;
        if (!enabled || !Policy::ShouldBroadcast(iv::GetMissionFlag() || bowling, nativeScene, paused,
                                                 hasMissionCam)) {
            StopBroadcast(net);
            return;
        }
        if (broadcasting_ && nowMs - sentMs_ < 50u) return;
        uint32_t root = 0;
        iv::GetRootCam(&root);
        const auto cam = static_cast<iv::Camera>(root);
        if (!iv::DoesCamExist(cam)) return;

        // Sample the final rendered pose, including blending between script cameras.
        MissionCameraPayload pose{};
        pose.active = 1;
        pose.episode = LocalEpisode();
        iv::GetCamPos(cam, &pose.posX, &pose.posY, &pose.posZ);
        iv::GetCamRot(cam, &pose.rotX, &pose.rotY, &pose.rotZ);
        iv::GetCamFov(cam, &pose.fov);
        float x = 0, y = 0, z = 0;
        const iv::Ped me = iv::GetLocalPlayerPed();
        iv::GetCharCoordinates(me, &x, &y, &z);
        if (Policy::IsDeviceCloseUp(pose, iv::IsCharInAnyCar(me), x, y, z)) {
            StopBroadcast(net);
            return;
        }
        uint32_t interior = 0, mine = 0;
        iv::GetInteriorAtCoords(pose.posX, pose.posY, pose.posZ, &interior);
        iv::GetInteriorFromChar(iv::GetLocalPlayerPed(), &mine);
        // A view into another building than his own: he cannot tell, and the Partner keeps his view.
        pose.reserved = !interior || !mine ? Policy::Outdoors : interior == mine ? Policy::Indoors : 0;
        if (!Policy::IsValid(pose)) return;
        if (!broadcasting_) GCIV_LOG("Mission camera: broadcasting host scripted view, %.1f m from him", std::hypot(pose.posX - x, pose.posY - y, pose.posZ - z));
        broadcasting_ = true;
        sentMs_ = nowMs;
        net.SendUnreliable(MsgType::MissionCamera, pose);
    }

    void TickPartner(uint32_t nowMs, bool enabled, Policy::SceneBlock scene, bool paused,
                     iv::Camera ignoredLocalCam) {
        const bool blocked = !enabled || scene.blocksPlayback || paused || !iv::IsScreenFadedIn() ||
                             remotePose_.episode != LocalEpisode();
        const bool hadPose = remotePose_.active != 0;
        if (!Policy::KeepPose(remotePose_, nowMs - receivedMs_, blocked)) {
            if (hadPose) LogWhy(blocked ? (!enabled ? 1 : scene.blocksPlayback ? 2 : paused ? 3 : 4) : 5);
            ReleaseCamera(scene.preservesNativeCamera);
            return;
        }
        iv::Ped localPed = iv::GetLocalPlayerPed();
        float x = 0, y = 0, z = 0;
        if (!iv::DoesCharExist(localPed) || iv::IsCharDead(localPed)) {
            ReleaseCamera(false);
            return;
        }
        iv::GetCharCoordinates(localPed, &x, &y, &z);
        const bool localBranch = ScriptCameraBranchActive();
        const iv::Camera draw = localBranch ? ActiveDrawCamera() : 0;
        const bool foreignCamera = localBranch &&
                                   (camera_ == 0 || (draw != 0 && draw != camera_)) &&
                                   (ignoredLocalCam == 0 || draw != ignoredLocalCam);
        if (!Policy::CanView(remotePose_, nowMs - receivedMs_, x, y, z, false, foreignCamera)) {
            LogWhy(foreignCamera ? 6 : 7);
            ReleaseCamera(false);
            return;
        }
        uint32_t viewInterior = 0, myInterior = 0;
        iv::GetInteriorAtCoords(remotePose_.posX, remotePose_.posY, remotePose_.posZ, &viewInterior);
        iv::GetInteriorFromChar(localPed, &myInterior);
        if (!Policy::CanDrawRoom(viewInterior, myInterior, remotePose_.reserved)) {
            LogWhy(8);
            ReleaseCamera(false);
            return;
        }
        whyLogged_ = 0;

        const bool starting = !iv::DoesCamExist(camera_);
        if (starting) {
            camera_ = 0;
            iv::CreateScriptedCam(&camera_);
            if (!iv::DoesCamExist(camera_)) {
                camera_ = 0;
                remotePose_.active = 0;
                return;
            }
        }
        if (starting || poseChanged_) {
            iv::SetCamPos(camera_, remotePose_.posX, remotePose_.posY, remotePose_.posZ);
            iv::SetCamRot(camera_, remotePose_.rotX, remotePose_.rotY, remotePose_.rotZ);
            iv::SetCamFov(camera_, remotePose_.fov);
            poseChanged_ = false;
        }
        if (starting) {
            iv::SetCamActive(camera_, true);
            iv::SetCamPropagate(camera_, true);
            iv::ActivateScriptedCams(true);
            GCIV_LOG("Mission camera: displaying host scripted view");
        }
    }

    // Why a Host scripted view is not shown here (relayed to the server log, once per reason).
    void LogWhy(int why) {
        if (why == whyLogged_) return;
        whyLogged_ = why;
        static const char* const kText[] = {"", "disabled", "native scene or regroup", "paused",
                                            "screen not faded in or other episode", "pose expired",
                                            "local script camera active", "out of view range",
                                            "indoors, this player is not"};
        GCIV_LOG("Mission camera: host view not shown (%s)", kText[why]);
    }

    void ReleaseCamera(bool preserveLocalCamera) {
        const iv::Camera owned = camera_;
        camera_ = 0;
        if (!iv::DoesCamExist(owned)) return;
        const bool restoreGameplay = !preserveLocalCamera && ScriptCameraBranchActive() &&
                                     ActiveDrawCamera() == owned;
        iv::SetCamPropagate(owned, false);
        iv::SetCamActive(owned, false);
        if (restoreGameplay) iv::ActivateScriptedCams(false);
        iv::DestroyCam(owned);
        GCIV_LOG("Mission camera: released host scripted view");
    }

    MissionCameraPayload remotePose_{};
    policy::LatestSequence sequence_;
    uint32_t sourceHost_ = 0;
    uint32_t receivedMs_ = 0;
    uint32_t sentMs_ = 0;
    iv::Camera camera_ = 0;
    bool poseChanged_ = false;
    bool broadcasting_ = false;
    bool hostView_ = false;
    int whyLogged_ = 0;
};

} // namespace gciv
