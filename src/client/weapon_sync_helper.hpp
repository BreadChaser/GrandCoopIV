#pragma once
// Grand Coop IV - Host -> Partner Weapon Acquisition & Model-Swap Preservation
// Clean-room slot polling (slots 1..8 via GET_CHAR_WEAPON_IN_SLOT) + @SYS:WPN: relay.

#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"
#include "../shared/loadout_codec.hpp"
#include "../shared/weapon_loadout_policy.hpp"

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
        gate_ = {};
        hasApproved_ = false;
        pendingGrants_.clear();
        ledger_.Clear();
        lastPollMs_ = 0;
        lastAnnounceMs_ = 0;
        lastPartnerCheckMs_ = 0;
        pendingReplayTarget_ = 0;
        savedRestore_ = policy::Loadout{};
        savedPending_ = false;
        savedTries_ = 0;
        lastSavedCheckMs_ = 0;
    }

    // Partner: the loadout the server saved for this player. Each weapon is given once if the
    // Partner lacks it and its slot is free (never replacing another weapon); the entry is
    // finished once the weapon is held. Until then SavedRestoreSettled() is false, which keeps
    // the Partner from reporting a loadout that would overwrite the save.
    void SetSavedLoadout(const policy::Loadout& saved) {
        savedRestore_ = saved;
        savedPending_ = !saved.Empty();
        savedTries_ = 0;
        lastSavedCheckMs_ = 0;
    }
    bool SavedRestoreSettled() const { return !savedPending_; }

    // The Partner's own 8 slots as a loadout (what gets reported to the server).
    static policy::Loadout ReadLoadout(iv::Ped ped) {
        policy::WeaponSyncPolicy::SlotSnapshot cur[policy::WeaponSyncPolicy::kSlotCount]{};
        ReadSlots(ped, cur);
        policy::Loadout l;
        for (const auto& s : cur) if (s.weaponId != 0u) l.Set(s.weaponId, s.ammo);
        return l;
    }

    // Host: a scripted view (gun shop shelf) is on screen, see HostInventoryGate.
    void SetScriptedView(bool on) { scriptedView_ = on; }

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
            validForPoll = gate_.Ready(nowMs, Browsing(), cur);
        }

        policy::WeaponSyncPolicy::WeaponGrantMsg events[policy::WeaponSyncPolicy::kSlotCount]{};
        size_t count = diff_.UpdateAndDiff(cur, validForPoll, events);
        if (validForPoll) {
            std::copy(std::begin(cur), std::end(cur), approved_);
            hasApproved_ = true;
        }
        if (!net.IsConnected() || !hasRemotePlayers) return;

        if (validForPoll) {
            // The Host ped was not ready when the Partner joined: send the loadout now.
            if (pendingReplayTarget_ != 0) {
                uint32_t target = pendingReplayTarget_;
                pendingReplayTarget_ = 0;
                ReplayHostWeaponsToPartner(localPed, net, target);
            }
            // Self-heal: lost WPN messages or a wiped Partner never recover otherwise.
            if (static_cast<int32_t>(nowMs - lastAnnounceMs_) >=
                static_cast<int32_t>(policy::WeaponLoadoutPolicy::kHostAnnounceMs)) {
                lastAnnounceMs_ = nowMs;
                AnnounceLoadout(net, 0, cur);
            }
        }

        for (size_t i = 0; i < count; ++i) {
            GCIV_LOG("WeaponSync: Host sends weapon=%u ammo=%u notify=%d", events[i].weaponId, events[i].ammo, events[i].notify ? 1 : 0);
            SendWeaponMsg(net, 0, events[i].weaponId, events[i].ammo, events[i].notify);
        }
    }

    // Host replays its current weapons silently (notify=0) to a newly joined Partner.
    void ReplayHostWeaponsToPartner(iv::Ped localPed, NetClient& net, uint32_t targetPlayerId) {
        if (!net.IsConnected() || targetPlayerId == 0) return;
        // Never the raw slots: a shop may have put a weapon there that he only looks at.
        if (!iv::DoesCharExist(localPed) || iv::IsCharDead(localPed) || !hasApproved_) {
            GCIV_LOG("WeaponSync: Host loadout replay to player %u deferred (ped not ready)", targetPlayerId);
            pendingReplayTarget_ = targetPlayerId;
            return;
        }

        AnnounceLoadout(net, targetPlayerId, approved_);
    }

    // Partner receives @SYS:WPN:... (sysPayload is text after "@SYS:").
    // Queues into pendingGrants_ so cutscene/model-swap never wipes freshly synced weapons.
    bool OnPartnerSysCmd(const char* sysPayload) {
        if (sysPayload && std::strncmp(sysPayload, "WPL:", 4) == 0) {
            policy::WeaponSyncPolicy::WeaponGrantMsg l{};
            if (policy::WeaponLoadoutPolicy::Parse(sysPayload, l)) {
                // Authoritative loadout entry: remember it; TickPartner gives it if missing.
                ledger_.Record(l.weaponId, l.ammo);
            }
            return true;
        }
        if (!sysPayload || std::strncmp(sysPayload, "WPN:", 4) != 0) return false;
        policy::WeaponSyncPolicy::WeaponGrantMsg msg{};
        if (!policy::WeaponSyncPolicy::ParseSysBody(sysPayload, msg)) return true;
        GCIV_LOG("WeaponSync: Partner received weapon=%u ammo=%u", msg.weaponId, msg.ammo);
        ledger_.Record(msg.weaponId, msg.ammo);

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
    void TickPartner(uint32_t nowMs, iv::Ped localPed, bool cutsceneActive, bool pendingModelChange,
                     const ToastFn& notifyFn) {
        if (cutsceneActive || pendingModelChange) return;
        if (!iv::DoesCharExist(localPed) || iv::IsCharDead(localPed) || !iv::IsScreenFadedIn()) return;
        QueueMissingFromLedger(nowMs, localPed);
        QueueSavedRestore(nowMs, localPed);
        if (pendingGrants_.empty()) return;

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

            GCIV_LOG("WeaponSync: Partner applies weapon=%u ammo=%u action=%d has=%d slotWep=%u", msg.weaponId, msg.ammo, static_cast<int>(action), hasWeapon ? 1 : 0, slotWep);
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
    // Re-queue Host weapons the Partner no longer holds (wiped by a cutscene, model swap or
    // mission script). Ammo is the Host's last announced amount.
    void QueueMissingFromLedger(uint32_t nowMs, iv::Ped localPed) {
        if (static_cast<int32_t>(nowMs - lastPartnerCheckMs_) <
            static_cast<int32_t>(policy::WeaponLoadoutPolicy::kPartnerCheckMs)) return;
        lastPartnerCheckMs_ = nowMs;
        policy::WeaponSyncPolicy::WeaponGrantMsg missing[policy::WeaponSyncPolicy::kSlotCount]{};
        size_t n = ledger_.Missing(
            [localPed](uint32_t w) {
                if (iv::HasCharGotWeapon(localPed, w)) return true;
                // Another weapon already fills that slot: leave it (WPN rules never replace it).
                uint32_t sw = 0, sa = 0, sm = 0;
                iv::GetCharWeaponInSlot(localPed, policy::WeaponSyncPolicy::SlotForWeapon(w), &sw, &sa, &sm);
                return policy::IsValidGiveableWeapon(sw);
            }, missing);
        for (size_t i = 0; i < n; ++i) {
            GCIV_LOG("WeaponSync: Partner is missing Host weapon=%u, re-giving ammo=%u",
                     missing[i].weaponId, missing[i].ammo);
            auto it = pendingGrants_.find(missing[i].weaponId);
            if (it == pendingGrants_.end()) pendingGrants_[missing[i].weaponId] = missing[i];
        }
    }

    // Saved-loadout restore: queue what is still missing, retire what is held or cannot fit.
    void QueueSavedRestore(uint32_t nowMs, iv::Ped localPed) {
        if (!savedPending_) return;
        if (lastSavedCheckMs_ != 0 && static_cast<int32_t>(nowMs - lastSavedCheckMs_) <
            static_cast<int32_t>(policy::WeaponLoadoutPolicy::kPartnerCheckMs)) return;
        lastSavedCheckMs_ = nowMs ? nowMs : 1u;
        bool anyLeft = false;
        for (auto& s : savedRestore_.slots) {
            if (s.weaponId == 0u) continue;
            if (iv::HasCharGotWeapon(localPed, s.weaponId)) {
                GCIV_LOG("WeaponSync: saved weapon=%u is held", s.weaponId);
                s = {};
                continue;
            }
            uint32_t sw = 0, sa = 0, sm = 0;
            iv::GetCharWeaponInSlot(localPed, policy::WeaponSyncPolicy::SlotForWeapon(s.weaponId), &sw, &sa, &sm);
            if (policy::IsValidGiveableWeapon(sw)) {
                GCIV_LOG("WeaponSync: saved weapon=%u skipped, slot holds weapon=%u", s.weaponId, sw);
                s = {};
                continue;
            }
            if (savedTries_ < kSavedMaxTries) {
                GCIV_LOG("WeaponSync: Partner restores saved weapon=%u ammo=%u", s.weaponId, s.ammo);
                pendingGrants_[s.weaponId] = {s.weaponId, s.ammo, false};
            }
            anyLeft = true;
        }
        if (anyLeft) ++savedTries_;
        savedPending_ = anyLeft;
    }

    // Sends every held weapon as @SYS:WPL (target 0 = everyone else).
    static void AnnounceLoadout(NetClient& net, uint32_t targetPlayerId,
                                const policy::WeaponSyncPolicy::SlotSnapshot cur[policy::WeaponSyncPolicy::kSlotCount]) {
        for (uint32_t i = 0; i < policy::WeaponSyncPolicy::kSlotCount; ++i) {
            if (cur[i].weaponId == 0 || cur[i].ammo == 0) continue;
            char body[48]{};
            if (!policy::WeaponLoadoutPolicy::Format(cur[i].weaponId, cur[i].ammo, body, sizeof(body))) continue;
            // The 15 s re-announce (target 0) stays quiet; only the join replay is logged.
            if (targetPlayerId != 0) {
                GCIV_LOG("WeaponSync: Host sends loadout weapon=%u ammo=%u to player %u",
                         cur[i].weaponId, cur[i].ammo, targetPlayerId);
            }
            CoopCmdPayload cmd{};
            cmd.kind           = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
            cmd.targetPlayerId = targetPlayerId;
            std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:%s", body);
            net.SendReliable(MsgType::CoopCmd, cmd);
        }
    }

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
    bool Browsing() const { return scriptedView_ || !iv::IsPlayerControlOn(iv::GetPlayerId()); }

    policy::HostInventoryGate gate_;
    policy::WeaponSyncPolicy::SlotSnapshot approved_[policy::WeaponSyncPolicy::kSlotCount]{}; // last settled inventory
    bool hasApproved_ = false;
    bool scriptedView_ = false;
    std::unordered_map<uint32_t, policy::WeaponSyncPolicy::WeaponGrantMsg> pendingGrants_;
    policy::PartnerLoadoutLedger ledger_;
    uint32_t lastPollMs_ = 0;
    uint32_t lastAnnounceMs_ = 0;
    uint32_t lastPartnerCheckMs_ = 0;
    uint32_t pendingReplayTarget_ = 0;
    static constexpr uint32_t kSavedMaxTries = 15u;
    policy::Loadout savedRestore_{};
    bool     savedPending_ = false;
    uint32_t savedTries_ = 0;
    uint32_t lastSavedCheckMs_ = 0;
};

} // namespace gciv
