#pragma once
// Rig builds only: while plugins/playtest-camera.txt exists ("dx dy dz", metres from the local
// player), a script camera stands there and looks at him, like a shop or mission view does.
#ifdef GCIV_PLAYTEST

#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "../shared/playtest_script_policy.hpp"

#include <cmath>
#include <fstream>
#include <sstream>

namespace gciv {

class PlaytestCamera {
public:
    void Tick(uint32_t nowMs) {
        if (nowMs - lastMs_ < 500u) return;
        lastMs_ = nowMs;
        float dx = 0, dy = 0, dz = 0;
        std::ifstream in(Logger::Instance().GetAsiDir() + "playtest-camera.txt");
        std::stringstream text;
        text << in.rdbuf();
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (!in || !iv::DoesCharExist(me) || !policy::PlaytestScriptPolicy::ParseCoords(text.str(), dx, dy, dz)) {
            Release();
            return;
        }
        if (iv::DoesCamExist(cam_)) return;
        iv::CreateScriptedCam(&cam_);
        if (!iv::DoesCamExist(cam_)) return;
        float x = 0, y = 0, z = 0;
        iv::GetCharCoordinates(me, &x, &y, &z);
        constexpr float kDeg = 57.29578f;
        iv::SetCamPos(cam_, x + dx, y + dy, z + dz);
        iv::SetCamRot(cam_, std::atan2(-dz, std::hypot(dx, dy)) * kDeg, 0.0f, std::atan2(dx, -dy) * kDeg);
        iv::SetCamFov(cam_, 50.0f);
        iv::SetCamActive(cam_, true);
        iv::SetCamPropagate(cam_, true);
        iv::ActivateScriptedCams(true);
        GCIV_LOG("Playtest: camera on at offset %.1f %.1f %.1f", dx, dy, dz);
    }

    void Release() {
        if (!iv::DoesCamExist(cam_)) return;
        iv::SetCamPropagate(cam_, false);
        iv::SetCamActive(cam_, false);
        iv::ActivateScriptedCams(false);
        iv::DestroyCam(cam_);
        cam_ = 0;
        GCIV_LOG("Playtest: camera off");
    }

private:
    iv::Camera cam_ = 0;
    uint32_t lastMs_ = 0;
};

} // namespace gciv

#endif // GCIV_PLAYTEST
