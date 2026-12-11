#pragma once
// Grand Coop IV - Host -> Partner Weapon Acquisition & Model-Swap Preservation
// Clean-room slot polling (slots 1..8 via GET_CHAR_WEAPON_IN_SLOT) + @SYS:WPN: relay.

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>

namespace gciv {

struct PedWeaponSnapshot {
    policy::WeaponSyncPolicy::SlotSnapshot slots[policy::WeaponSyncPolicy::kSlotCount]{};
    uint32_t currentWeapon = 0;
    bool     valid         = false;
};

inline void SnapshotPedWeapons(iv::Ped ped, PedWeaponSnapshot& out) {
    out = PedWeaponSnapshot{};
    if (!iv::DoesCharExist(ped)) return;
    iv::GetCurrentCharWeapon(ped, &out.currentWeapon);
    for (uint32_t i = 0; i < policy::WeaponSyncPolicy::kSlotCount; ++i) {
        uint32_t slot = policy::WeaponSyncPolicy::kMinSlot + i;
        uint32_t wep = 0, ammo = 0, mdl = 0;
        iv::GetCharWeaponInSlot(ped, slot, &wep, &ammo, &mdl);
        if (policy::IsValidGiveableWeapon(wep)) {
            uint32_t clamped = policy::WeaponSyncPolicy::ClampAmmo(wep, ammo);
            if (clamped > 0) {
                out.slots[i].weaponId = wep;
                out.slots[i].ammo     = clamped;
            }
        }
    }
    out.valid = true;
}

inline void RestorePedWeapons(iv::Ped ped, const PedWeaponSnapshot& snap) {
    if (!snap.valid || !iv::DoesCharExist(ped)) return;
    for (uint32_t i = 0; i < policy::WeaponSyncPolicy::kSlotCount; ++i) {
        uint32_t wep  = snap.slots[i].weaponId;
        uint32_t ammo = snap.slots[i].ammo;
        if (!policy::IsValidGiveableWeapon(wep) || ammo == 0) continue;
        iv::GiveDelayedWeaponToChar(ped, wep, ammo, false);
    }
    if (policy::IsValidGiveableWeapon(snap.currentWeapon) &&
        iv::HasCharGotWeapon(ped, snap.currentWeapon)) {
        iv::SetCurrentCharWeapon(ped, snap.currentWeapon, true);
    }
}

class WeaponSyncHelper {
public:
    using ToastFn = std::function<void(const std::string&)>;

    void Reset() {
        diff_.Reset();
        pendingGrants_.clear();
        lastPollMs_ = 0;
    }

    // Host polls its own slots 1..8 every 500ms; broadcasts @SYS:WPN:<id>:<ammo>:<notify>
    // whenever Host acquires a new weapon or gains significant ammo.
    void TickHost(uint32_t nowMs, iv::Ped localPed, NetClient& net, bool hasRemotePlayers) {
        if (lastPollMs_ != 0 && static_cast<int32_t>(nowMs - lastPollMs_) < 500) return;
        lastPollMs_ = nowMs;

        bool validForPoll = iv::DoesCharExist(localPed) &&
                            !iv::IsCharDead(localPed) &&
                            iv::IsScreenFadedIn();
        policy::WeaponSyncPolicy::SlotSnapshot cur[policy::WeaponSyncPolicy::kSlotCount]{};
        if (validForPoll) {
            ReadSlots(localPed, cur);
        }

        policy::WeaponSyncPolicy::WeaponGrantMsg events[policy::WeaponSyncPolicy::kSlotCount]{};
        size_t count = diff_.UpdateAndDiff(cur, validForPoll, events);
        if (count == 0 || !net.IsConnected() || !hasRemotePlayers) return;

        for (size_t i = 0; i < count; ++i) {
            SendWeaponMsg(net, 0, events[i].weaponId, events[i].ammo, events[i].notify);
        }
    }

    // Host replays its current weapons silently (notify=0) to a newly joined Partner.
    void ReplayHostWeaponsToPartner(iv::Ped localPed, NetClient& net, uint32_t targetPlayerId) {
        if (!net.IsConnected() || targetPlayerId == 0) return;
        if (!iv::DoesCharExist(localPed) || iv::IsCharDead(localPed)) return;

        policy::WeaponSyncPolicy::SlotSnapshot cur[policy::WeaponSyncPolicy::kSlotCount]{};
        ReadSlots(localPed, cur);

        // Ensure Host diff baseline is seeded without emitting spurious live events
        if (!diff_.IsBaselineReady()) {
            policy::WeaponSyncPolicy::WeaponGrantMsg dummy[policy::WeaponSyncPolicy::kSlotCount]{};
            diff_.UpdateAndDiff(cur, true, dummy);
        }

        for (uint32_t i = 0; i < policy::WeaponSyncPolicy::kSlotCount; ++i) {
            if (cur[i].weaponId != 0 && cur[i].ammo > 0) {
                SendWeaponMsg(net, targetPlayerId, cur[i].weaponId, cur[i].ammo, false);
            }
        }
    }

    // Partner receives @SYS:WPN:... (sysPayload is text after "@SYS:").
    // Queues into pendingGrants_ so cutscene/model-swap never wipes freshly synced weapons.
    bool OnPartnerSysCmd(const char* sysPayload) {
        if (!sysPayload || std::strncmp(sysPayload, "WPN:", 4) != 0) return false;
        policy::WeaponSyncPolicy::WeaponGrantMsg msg{};
        if (!policy::WeaponSyncPolicy::ParseSysBody(sysPayload, msg)) return true;

        auto it = pendingGrants_.find(msg.weaponId);
        if (it == pendingGrants_.end()) {
            pendingGrants_[msg.weaponId] = msg;
        } else {
            if (msg.ammo > it->second.ammo) it->second.ammo = msg.ammo;
            it->second.notify = it->second.notify || msg.notify;
        }
        return true;
    }

    // Partner flushes queued weapon grants once safe (not in cutscene, not mid-model-swap, alive, faded in).
    void TickPartner(iv::Ped localPed, bool cutsceneActive, bool pendingModelChange, const ToastFn& notifyFn) {
        if (pendingGrants_.empty()) return;
        if (cutsceneActive || pendingModelChange) return;
        if (!iv::DoesCharExist(localPed) || iv::IsCharDead(localPed) || !iv::IsScreenFadedIn()) return;

        int notifiedNewCount = 0;
        uint32_t lastNotifiedWep = 0;

        for (const auto& kv : pendingGrants_) {
            const auto& msg = kv.second;
            uint32_t slot = policy::WeaponSyncPolicy::SlotForWeapon(msg.weaponId);
            if (slot < policy::WeaponSyncPolicy::kMinSlot || slot > policy::WeaponSyncPolicy::kMaxSlot) continue;

            uint32_t slotWep = 0, slotAmmo = 0, slotMdl = 0;
            iv::GetCharWeaponInSlot(localPed, slot, &slotWep, &slotAmmo, &slotMdl);
            bool hasWeapon = iv::HasCharGotWeapon(localPed, msg.weaponId);
            uint32_t curAmmo = 0;
            if (hasWeapon) {
                iv::GetAmmoInCharWeapon(localPed, msg.weaponId, &curAmmo);
            }

            uint32_t targetAmmo = 0;
            auto action = policy::WeaponSyncPolicy::DecidePartnerApply(
                msg.weaponId, msg.ammo, hasWeapon, slotWep, curAmmo, msg.notify, targetAmmo);

            if (action == policy::WeaponSyncPolicy::PartnerWeaponAction::GiveNewWeapon) {
                iv::GiveDelayedWeaponToChar(localPed, msg.weaponId, targetAmmo, false);
                if (msg.notify) {
                    ++notifiedNewCount;
                    lastNotifiedWep = msg.weaponId;
                }
            } else if (action == policy::WeaponSyncPolicy::PartnerWeaponAction::UpgradeAmmoOnly) {
                iv::SetCharAmmo(localPed, msg.weaponId, targetAmmo);
            }
        }
        pendingGrants_.clear();

        if (notifyFn && notifiedNewCount > 0) {
            if (notifiedNewCount == 1) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "Host received %s - synced",
                              policy::WeaponSyncPolicy::WeaponDisplayName(lastNotifiedWep));
                notifyFn(buf);
            } else {
                notifyFn("Host weapons synced");
            }
        }
    }

private:
    static void ReadSlots(iv::Ped ped, policy::WeaponSyncPolicy::SlotSnapshot out[policy::WeaponSyncPolicy::kSlotCount]) {
        for (uint32_t i = 0; i < policy::WeaponSyncPolicy::kSlotCount; ++i) {
            uint32_t slot = policy::WeaponSyncPolicy::kMinSlot + i;
            uint32_t wep = 0, ammo = 0, mdl = 0;
            iv::GetCharWeaponInSlot(ped, slot, &wep, &ammo, &mdl);
            if (policy::IsValidGiveableWeapon(wep)) {
                uint32_t clamped = policy::WeaponSyncPolicy::ClampAmmo(wep, ammo);
                if (clamped > 0) {
                    out[i].weaponId = wep;
                    out[i].ammo     = clamped;
                }
            }
        }
    }

    static void SendWeaponMsg(NetClient& net, uint32_t targetPlayerId,
                              uint32_t weaponId, uint32_t ammo, bool notify) {
        char body[48]{};
        if (!policy::WeaponSyncPolicy::FormatSysBody(weaponId, ammo, notify, body, sizeof(body))) return;
        CoopCmdPayload cmd{};
        cmd.kind           = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        cmd.targetPlayerId = targetPlayerId;
        std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:%s", body);
        net.SendReliable(MsgType::CoopCmd, cmd);
    }

    policy::WeaponInventoryDiff diff_;
    std::unordered_map<uint32_t, policy::WeaponSyncPolicy::WeaponGrantMsg> pendingGrants_;
    uint32_t lastPollMs_ = 0;
};

} // namespace gciv
