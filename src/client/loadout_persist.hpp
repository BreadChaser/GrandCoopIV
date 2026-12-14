#pragma once
// Grand Coop IV - Partner weapon loadout persistence (client side).
// Receives the loadout the server saved for this player (@SYS:LDS:), hands it to the weapon
// helper to restore, and reports the Partner's own loadout (@SYS:LDO:) when it changes and is
// stable. Decisions live in src/shared/persist_policy.hpp and loadout_codec.hpp.

#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "weapon_sync_helper.hpp"
#include "../shared/loadout_codec.hpp"
#include "../shared/persist_policy.hpp"
#include "../shared/protocol.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace gciv {

// Everything the report gate needs from the live game (shared with the outfit watcher).
inline policy::PersistSafety::Inputs ReadPersistInputs(iv::Ped me, bool connected, bool isHost, bool cutsceneActive,
                                                       bool modelSwapPending, uint32_t msSinceDisturbance) {
    policy::PersistSafety::Inputs in;
    in.connected = connected;
    in.isHost = isHost;
    in.pedExists = iv::DoesCharExist(me);
    in.dead = in.pedExists ? iv::IsCharDead(me) : true;
    in.cutsceneActive = cutsceneActive;
    in.modelSwapPending = modelSwapPending;
    in.loadscreen = IVHooks::Instance().IsLoadscreenShown();
    in.screenFadedIn = iv::IsScreenFadedIn();
    in.controlOn = iv::IsPlayerControlOn(iv::GetPlayerId());
    in.msSinceDisturbance = msSinceDisturbance;
    return in;
}

class LoadoutPersist {
public:
    void Reset() {
        assembler_.Reset();
        serverLoaded_ = false;
        saved_ = policy::Loadout{};
        baselineHash_ = 0;
        debounce_.Reset();
        lastPollMs_ = 0;
        settledSinceMs_ = 0;
    }

    // "LDS:..." (text after "@SYS:") from the server. Partners hand the saved loadout to the
    // weapon helper; the Host only notes that the server answered.
    void OnServerSys(const char* sysPayload, bool isHost, WeaponSyncHelper& weapons) {
        policy::LoadoutCodec::Fragment f;
        policy::Loadout done;
        if (!policy::LoadoutCodec::Parse(sysPayload, "LDS", f) || !assembler_.Add(f, done)) return;
        serverLoaded_ = true;
        saved_ = done;
        baselineHash_ = done.Hash();
        GCIV_LOG("LoadoutSync: server saved loadout has %u weapons%s", static_cast<unsigned>(done.Count()),
                 isHost ? " (Host: not applied)" : "");
        if (!isHost) weapons.SetSavedLoadout(done);
    }

    void Tick(uint32_t nowMs, bool connected, bool isHost, bool cutsceneActive, bool modelSwapPending,
              uint32_t msSinceDisturbance, NetClient& net, WeaponSyncHelper& weapons) {
        if (!connected) { if (serverLoaded_) Reset(); return; }
        if (isHost || !serverLoaded_) return;
        if (lastPollMs_ != 0 && static_cast<int32_t>(nowMs - lastPollMs_) < 500) return;
        lastPollMs_ = nowMs ? nowMs : 1u;

        // Never report before the saved loadout has been given back, or it would overwrite the save.
        if (!weapons.SavedRestoreSettled()) { settledSinceMs_ = 0; debounce_.Reset(); return; }
        if (settledSinceMs_ == 0) settledSinceMs_ = nowMs ? nowMs : 1u;

        iv::Ped me = iv::GetLocalPlayerPed();
        const bool safe = policy::PersistSafety::SafeToReport(
            ReadPersistInputs(me, connected, isHost, cutsceneActive, modelSwapPending, msSinceDisturbance)) &&
            static_cast<int32_t>(nowMs - settledSinceMs_) >= 3000;
        if (!safe) { debounce_.Update(nowMs, false, 0, 0); return; }

        const policy::Loadout cur = WeaponSyncHelper::ReadLoadout(me);
        if (!policy::LoadoutReportPolicy::CanReport(cur)) { debounce_.Update(nowMs, false, 0, 0); return; }
        if (!debounce_.Update(nowMs, true, cur.Hash(), baselineHash_, policy::LoadoutReportPolicy::StableMs(cur, saved_)))
            return;
        Report(cur, net);
        baselineHash_ = cur.Hash();
        saved_ = cur;
    }

private:
    void Report(const policy::Loadout& l, NetClient& net) {
        char body[policy::LoadoutCodec::kMaxMsgs][policy::LoadoutCodec::kBodyMax]{};
        const size_t n = policy::LoadoutCodec::Encode("LDO", ++setCounter_, l, body);
        GCIV_LOG("LoadoutSync: reporting %u weapons to the server (set %u)", static_cast<unsigned>(l.Count()), setCounter_);
        for (size_t i = 0; i < n; ++i) {
            CoopCmdPayload cmd{};
            cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
            std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:%.56s", body[i]);
            net.SendReliable(MsgType::CoopCmd, cmd);
        }
    }

    policy::LoadoutAssembler assembler_;
    policy::ChangeDebouncer  debounce_;
    policy::Loadout          saved_{};
    bool     serverLoaded_   = false;
    uint32_t baselineHash_   = 0;
    uint32_t setCounter_     = 0;
    uint32_t lastPollMs_     = 0;
    uint32_t settledSinceMs_ = 0;
};

} // namespace gciv
