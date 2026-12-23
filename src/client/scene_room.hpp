#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "../shared/scene_room_policy.hpp"

#include <string>

namespace gciv {

// During a scene the Partner's camera is in the same room as the Host's (SceneRoom).
class SceneRoomSync {
public:
    bool OnMessage(const char* text) { return room_.OnMessage(text); }

    // Host, while a scene plays: every change, and all again each second.
    void TickHost(uint32_t nowMs, const std::string& scene, NetClient& net) {
#ifdef GCIV_PLAYTEST
        Trace("host", nowMs);
#endif
        const uint32_t key = Own();
        if (sentMs_ != 0 && key == sent_ && nowMs - sentMs_ < 1000u) return;
        sent_ = key;
        sentMs_ = nowMs ? nowMs : 1u;
        CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        policy::SceneRoom::Format(cmd.text, sizeof(cmd.text), key, policy::SceneRoom::Scene(scene.c_str()));
        net.SendReliable(MsgType::CoopCmd, cmd);
    }

    void TickPartner(uint32_t nowMs, const std::string& scene) {
#ifdef GCIV_PLAYTEST
        Trace("partner", nowMs);
#endif
        const uint32_t key = room_.Tick(Own(), policy::SceneRoom::Scene(scene.c_str()), nowMs);
        if (key == 0) return;
        iv::SetRoomForViewportByKey(iv::GetGameViewportId(), key);
        GCIV_LOG("SceneRoom: camera had no room, put into %08X (now %08X)", key, Own());
    }

private:
#ifdef GCIV_PLAYTEST
    void Trace(const char* who, uint32_t nowMs) {
        if (nowMs - traceMs_ < 1000u) return;
        traceMs_ = nowMs;
        uint32_t cam = 0, atCam = 0, atMe = 0, mine = 0;
        float x = 0, y = 0, z = 0, px = 0, py = 0, pz = 0;
        iv::GetRootCam(&cam);
        if (cam != 0) iv::GetCamPos(cam, &x, &y, &z);
        iv::GetInteriorAtCoords(x, y, z, &atCam);
        const iv::Ped me = iv::GetLocalPlayerPed();
        iv::GetCharCoordinates(me, &px, &py, &pz);
        iv::GetInteriorFromChar(me, &mine);
        iv::GetInteriorAtCoords(px, py, pz, &atMe);
        GCIV_LOG("SceneRoomTrace: %s view %d room %08X host %08X, cam %u (%.1f,%.1f,%.1f) house %u, me (%.1f,%.1f,%.1f) house %u at me %u key %08X", who,
                 iv::GetGameViewportId(), Own(), room_.hostKey, cam, x, y, z, atCam, px, py, pz, mine, atMe, iv::GetCharRoomKey(me));
    }
    uint32_t traceMs_ = 0;
#endif
    static uint32_t Own() { return iv::GetKeyForViewportInRoom(iv::GetGameViewportId()); }

    policy::SceneRoom room_;
    uint32_t sent_ = 0, sentMs_ = 0;
};

} // namespace gciv
