#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "remote_player_sync.hpp"
#include "../shared/protocol.hpp"
#include "../shared/room_share_policy.hpp"

#include <cmath>
#include <cstdio>
#include <unordered_map>

namespace gciv {

// Shares each player's interior room so teleported players and remote copies are bound to the
// room the real player is in (see RoomSharePolicy).
class RoomShare {
public:
    void OnRoom(uint32_t sender, uint32_t key) { announced_[sender] = key; }

    void Tick(uint32_t nowMs, NetClient& net, iv::Ped me, const std::unordered_map<uint32_t, RemotePlayer>& players) {
        if (!net.IsConnected() || !iv::DoesCharExist(me) || nowMs - lastMs_ < 250u) return;
        lastMs_ = nowMs;
        using P = policy::RoomSharePolicy;

        uint32_t myInterior = 0;
        iv::GetInteriorFromChar(me, &myInterior);
        const uint32_t myKey = myInterior ? iv::GetCharRoomKey(me) : 0u;
        if (sender_.Update(myKey, nowMs)) {
            CoopCmdPayload cmd{};
            cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
            std::memcpy(cmd.text, "@SYS:", 5);
            P::Format(cmd.text + 5, sizeof(cmd.text) - 5, myKey);
            net.SendReliable(MsgType::CoopCmd, cmd);
        }

        float mx = 0, my = 0, mz = 0;
        iv::GetCharCoordinates(me, &mx, &my, &mz);
        uint32_t interiorAtMe = 0;
        iv::GetInteriorAtCoords(mx, my, mz, &interiorAtMe);
        if (interiorAtMe && !myInterior && !iv::IsCharInAnyCar(me)) {
            if (!unboundSinceMs_) unboundSinceMs_ = nowMs ? nowMs : 1u;
        } else {
            unboundSinceMs_ = 0;
        }

        for (const auto& kv : players) {
            const RemotePlayer& rp = kv.second;
            const auto it = announced_.find(kv.first);
            if (it == announced_.end() || !rp.hasState) continue;
            const uint32_t key = it->second;
            const auto& st = rp.state;

            // The copy.
            if (iv::DoesCharExist(rp.ped) && !iv::IsCharInAnyCar(rp.ped) && !(st.flags & PF_IN_VEHICLE)) {
                float cx = 0, cy = 0, cz = 0;
                iv::GetCharCoordinates(rp.ped, &cx, &cy, &cz);
                uint32_t interiorAtCopy = 0;
                iv::GetInteriorAtCoords(cx, cy, cz, &interiorAtCopy);
                const auto action = P::ForCopy(iv::GetCharRoomKey(rp.ped), key,
                                               std::hypot(cx - st.posX, cy - st.posY), interiorAtCopy);
                if (action == P::CopyAction::Bind) {
                    iv::ActivateInterior(interiorAtCopy, true);
                    iv::SetCharRoomKey(rp.ped, key);
                    GCIV_LOG("RoomShare: bound copy of id=%u to room 0x%08X", kv.first, key);
                } else if (action == P::CopyAction::Clear) {
                    iv::Call<void>(0x405B16CFu, rp.ped);  // CLEAR_ROOM_FOR_CHAR
                }
            }

            // Our own player after a teleport.
            uint32_t interiorAtMate = 0;
            iv::GetInteriorAtCoords(st.posX, st.posY, st.posZ, &interiorAtMate);
            if (P::ShouldRepairOwn(interiorAtMe, myInterior, unboundSinceMs_, lastRepairMs_, nowMs, key,
                                   interiorAtMate, std::hypot(mx - st.posX, my - st.posY))) {
                lastRepairMs_ = nowMs ? nowMs : 1u;
                iv::ActivateInterior(interiorAtMe, true);
                iv::SetCharRoomKey(me, key);
                iv::LoadSceneForRoomByKey(interiorAtMe, key);
                GCIV_LOG("RoomShare: bound own player to teammate id=%u room 0x%08X after a teleport", kv.first, key);
            }
        }
    }

    void Reset() { *this = {}; }

private:
    std::unordered_map<uint32_t, uint32_t> announced_;
    policy::RoomSharePolicy::Sender sender_;
    uint32_t lastMs_ = 0, unboundSinceMs_ = 0, lastRepairMs_ = 0;
};

} // namespace gciv
