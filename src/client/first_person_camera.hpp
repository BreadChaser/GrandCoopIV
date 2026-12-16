#pragma once

#include "config.hpp"
#include "iv_natives.hpp"
#include "../shared/first_person_policy.hpp"

#include <cmath>

namespace gciv {

// Built-in first-person camera driven strictly through documented GTA IV natives.
// Positions a scripted camera at the local ped's head bone and follows the
// underlying game camera's rotation so mouse/stick look and aiming stay native.
class FirstPersonCamera {
public:
    iv::Camera OwnedCamera() const {
        return (cam_ != 0 && iv::DoesCamExist(cam_)) ? cam_ : 0;
    }

    bool IsActive() const { return cam_ != 0; }

    void Tick(const ClientConfig& cfg, bool connected, bool cutsceneActive, bool regrouping,
              bool coopScriptCamActive, bool pauseMenuOpen, bool charStudioOpen) {
        if (cam_ != 0 && !iv::DoesCamExist(cam_)) {
            ClearHandleOnly();
        }

        const bool scriptBranch = ScriptCameraBranchActive();
        const iv::Camera drawCam = scriptBranch ? ActiveDrawCamera() : 0;
        const bool foreignScriptCam =
            (cam_ == 0) ? (scriptBranch || drawCam != 0)
                        : (scriptBranch && drawCam != 0 && drawCam != cam_);

        const iv::Player pid = iv::GetPlayerId();
        const iv::Ped ped = iv::GetLocalPlayerPed();
        const bool pedValid = iv::DoesCharExist(ped);

        iv::Camera gameCam = 0;
        iv::GetGameCam(&gameCam);
        const bool gameCamValid = iv::DoesCamExist(gameCam);
        float gameFov = Policy::kBaseGameFov;
        if (gameCamValid) {
            iv::GetCamFov(gameCam, &gameFov);
        }

        Policy::SuspendSignals signals{};
        signals.enabled             = cfg.firstPerson;
        signals.connected           = connected;
        signals.loadscreen          = false;
        signals.pedValid            = pedValid;
        signals.gameCamValid        = gameCamValid;
        signals.cutsceneActive      = cutsceneActive;
        signals.regrouping          = regrouping;
        signals.coopScriptCamActive = coopScriptCamActive;
        signals.foreignScriptCam    = foreignScriptCam;
        // CAN_PHONE_BE_SEEN_ON_SCREEN reads true whenever the phone may be shown, not when it is out.
        signals.phoneActive         = iv::IsMobilePhoneCallOngoing();
        signals.pauseMenuActive     = pauseMenuOpen;
        signals.screenFaded         = !iv::IsScreenFadedIn() || iv::IsScreenFadedOut();
        signals.deadOrArrested      = !pedValid || iv::IsPlayerDead(pid) || iv::IsCharDead(ped) ||
                                      !iv::IsPlayerPlaying(pid) || iv::HasCharBeenArrested(ped);
        signals.ragdoll             = pedValid && iv::IsPedRagdoll(ped);
        signals.charStudioOpen      = charStudioOpen;
        signals.playerControlOff    = !iv::IsPlayerControlOn(pid);
        signals.zoomedScope         = gameCamValid && Policy::IsZoomedScopeFov(gameFov);

        switch (Policy::Evaluate(signals, cam_ != 0)) {
            case Policy::Action::Inactive:
                LogBlocked(signals);
                return;
            case Policy::Action::ReleaseRestoreGameCam:
                ReleaseCamera(false);
                return;
            case Policy::Action::ReleasePreserveScriptCam:
                ReleaseCamera(true);
                return;
            case Policy::Action::Update:
                UpdateCamera(ped, gameCam, gameFov, scriptBranch);
                return;
        }
    }

    void OnLoadingOrMissingPed(bool loadscreen) {
        if (loadscreen) {
            ClearHandleOnly();
        } else {
            ReleaseCamera(false);
        }
    }

    void Reset(bool preserveScriptBranch) {
        ReleaseCamera(preserveScriptBranch);
    }

    void ClearHandleOnly() {
        cam_ = 0;
        lastNearClip_ = 0.0f;
    }

private:
    using Policy = policy::FirstPersonPolicy;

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

    // Diagnostics: say which suspend signals keep an enabled first-person view off.
    void LogBlocked(const Policy::SuspendSignals& s) {
        if (!s.enabled) return;
        const uint32_t now = GetTickCount();
        if (lastBlockLogMs_ != 0 && now - lastBlockLogMs_ < 4000u) return;
        lastBlockLogMs_ = now ? now : 1u;
        GCIV_LOG("FirstPerson: blocked conn=%d ped=%d gcam=%d cs=%d rg=%d coop=%d fs=%d ph=%d pm=%d fd=%d dead=%d rag=%d st=%d ctl=%d zoom=%d",
                 s.connected, s.pedValid, s.gameCamValid, s.cutsceneActive, s.regrouping,
                 s.coopScriptCamActive, s.foreignScriptCam, s.phoneActive, s.pauseMenuActive,
                 s.screenFaded, s.deadOrArrested, s.ragdoll, s.charStudioOpen, s.playerControlOff,
                 s.zoomedScope);
    }
    void LogOnce(uint32_t bit, const char* msg) {
        const uint32_t now = GetTickCount();
        if ((loggedBits_ & bit) && now - lastBlockLogMs_ < 4000u) return;
        loggedBits_ |= bit;
        lastBlockLogMs_ = now ? now : 1u;
        GCIV_LOG("%s", msg);
    }
    uint32_t lastBlockLogMs_ = 0;
    uint32_t loggedBits_ = 0;

    void UpdateCamera(iv::Ped ped, iv::Camera gameCam, float gameFov, bool scriptBranch) {
        Policy::PoseInput in{};
        iv::GetCharCoordinates(ped, &in.pedX, &in.pedY, &in.pedZ);
        Vec3Native head{};
        iv::GetPedBonePosition(ped, Policy::kHeadBoneId, 0.0f, 0.0f, 0.0f, &head);
        in.headX = head.x;
        in.headY = head.y;
        in.headZ = head.z;
        in.headBoneValid = true;
        iv::GetCamRot(gameCam, &in.rotX, &in.rotY, &in.rotZ);
        in.gameFov   = gameFov;
        in.inVehicle = iv::IsCharInAnyCar(ped);
        in.ducking   = !in.inVehicle && iv::IsCharDucking(ped);

        Policy::CameraPose pose{};
        if (!Policy::ComputePose(in, pose)) {
            LogOnce(1, "FirstPerson: blocked (head pose invalid)");
            ReleaseCamera(false);
            return;
        }

        const bool starting = (cam_ == 0 || !iv::DoesCamExist(cam_));
        if (starting) {
            cam_ = 0;
            iv::CreateScriptedCam(&cam_);
            if (!iv::DoesCamExist(cam_)) {
                LogOnce(2, "FirstPerson: blocked (could not create script camera)");
                ClearHandleOnly();
                return;
            }
            lastNearClip_ = 0.0f;
        }

        iv::SetCamPos(cam_, pose.posX, pose.posY, pose.posZ);
        iv::SetCamRot(cam_, pose.rotX, pose.rotY, pose.rotZ);
        iv::SetCamFov(cam_, pose.fov);
        if (starting || std::fabs(pose.nearClip - lastNearClip_) > 1e-4f) {
            iv::SetCamNearClip(cam_, pose.nearClip);
            lastNearClip_ = pose.nearClip;
        }

        if (starting || !iv::IsCamActive(cam_) || !iv::IsCamPropagating(cam_) || !scriptBranch) {
            iv::SetCamActive(cam_, true);
            iv::SetCamPropagate(cam_, true);
            iv::ActivateScriptedCams(true);
            if (starting) {
                GCIV_LOG("FirstPerson: activated head camera");
            }
        }
    }

    void ReleaseCamera(bool preserveScriptBranch) {
        const iv::Camera owned = cam_;
        ClearHandleOnly();
        if (!iv::DoesCamExist(owned)) return;

        const bool scriptBranch = ScriptCameraBranchActive();
        const iv::Camera draw = scriptBranch ? ActiveDrawCamera() : 0;
        const bool restoreGameplay = !preserveScriptBranch && scriptBranch &&
                                     (draw == owned || draw == 0);
        iv::SetCamPropagate(owned, false);
        iv::SetCamActive(owned, false);
        if (restoreGameplay) {
            iv::ActivateScriptedCams(false);
        }
        iv::DestroyCam(owned);
        GCIV_LOG("FirstPerson: released head camera (preserveBranch=%d)",
                 preserveScriptBranch ? 1 : 0);
    }

    iv::Camera cam_ = 0;
    float      lastNearClip_ = 0.0f;
};

} // namespace gciv
