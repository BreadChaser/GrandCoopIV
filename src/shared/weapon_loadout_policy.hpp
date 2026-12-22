#pragma once
// Grand Coop IV - Host -> Partner weapon loadout reconciliation (portable, no game headers).
//
// WPN: messages only fire when the Host's inventory changes, so a Partner that misses one
// (Host still loading when the Partner joined, Partner weapons wiped by a cutscene or model
// swap) stays unarmed forever. The Host therefore re-announces its whole loadout on a timer as
// @SYS:WPL:<weaponId>:<ammo>, and the Partner keeps a ledger of what the Host owns and re-gives
// whatever it is missing.

#include "sync_policies.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace gciv::policy {

// A gun shop puts the weapon in the Host's hands while it is only being looked at. The inventory
// counts once no shop view or script holds the Host any more and two polls in a row agree on it.
struct HostInventoryGate {
    static constexpr uint32_t kSettleMs = 1000u;

    bool Ready(uint32_t nowMs, bool browsing, const WeaponSyncPolicy::SlotSnapshot cur[WeaponSyncPolicy::kSlotCount]) {
        bool same = seen_;
        for (uint32_t i = 0; i < WeaponSyncPolicy::kSlotCount; ++i) {
            same = same && ids_[i] == cur[i].weaponId;
            ids_[i] = cur[i].weaponId;
        }
        seen_ = true;
        if (browsing) { browsed_ = true; browsedMs_ = nowMs; }
        if (browsed_ && nowMs - browsedMs_ >= kSettleMs) browsed_ = false;
        return same && !browsed_;
    }

private:
    uint32_t ids_[WeaponSyncPolicy::kSlotCount]{};
    uint32_t browsedMs_ = 0;
    bool seen_ = false, browsed_ = false;
};

struct WeaponLoadoutPolicy {
    static constexpr uint32_t kHostAnnounceMs  = 15000u;
    static constexpr uint32_t kPartnerCheckMs  = 2000u;

    static bool Format(uint32_t weaponId, uint32_t ammo, char* out, size_t outSize) {
        if (!out || outSize < 16 || !IsValidGiveableWeapon(weaponId)) return false;
        const uint32_t clamped = WeaponSyncPolicy::ClampAmmo(weaponId, ammo);
        if (clamped == 0u) return false;
        const int n = std::snprintf(out, outSize, "WPL:%u:%u", weaponId, clamped);
        return n > 0 && static_cast<size_t>(n) < outSize;
    }

    // sysPayload is the text after "@SYS:", e.g. "WPL:10:50".
    static bool Parse(const char* sysPayload, WeaponSyncPolicy::WeaponGrantMsg& out) {
        out = WeaponSyncPolicy::WeaponGrantMsg{};
        if (!sysPayload || std::strncmp(sysPayload, "WPL:", 4) != 0) return false;
        const char* p = sysPayload + 4;
        uint64_t vals[2] = {0, 0};
        for (int i = 0; i < 2; ++i) {
            if (*p < '0' || *p > '9') return false;
            while (*p >= '0' && *p <= '9') {
                vals[i] = vals[i] * 10u + static_cast<uint64_t>(*p - '0');
                if (vals[i] > 0xFFFFFFFFull) return false;
                ++p;
            }
            if (i == 0) {
                if (*p != ':') return false;
                ++p;
            }
        }
        if (*p != '\0') return false;
        const uint32_t wep = static_cast<uint32_t>(vals[0]);
        if (!IsValidGiveableWeapon(wep)) return false;
        const uint32_t ammo = WeaponSyncPolicy::ClampAmmo(wep, static_cast<uint32_t>(vals[1]));
        if (ammo == 0u) return false;
        out.weaponId = wep;
        out.ammo     = ammo;
        out.notify   = false;
        return true;
    }
};

// What the Host is known to own, one entry per inventory slot (a newer weapon replaces the
// previous one in the same slot, matching how the game stores them).
class PartnerLoadoutLedger {
public:
    void Clear() { for (auto& s : slots_) s = WeaponSyncPolicy::SlotSnapshot{}; }

    void Record(uint32_t weaponId, uint32_t ammo) {
        const uint32_t slot = WeaponSyncPolicy::SlotForWeapon(weaponId);
        if (slot < WeaponSyncPolicy::kMinSlot || slot > WeaponSyncPolicy::kMaxSlot) return;
        const uint32_t clamped = WeaponSyncPolicy::ClampAmmo(weaponId, ammo);
        if (clamped == 0u) return;
        slots_[slot - WeaponSyncPolicy::kMinSlot] = {weaponId, clamped};
    }

    // Fills `out` with ledger weapons the Partner does not hold (hasWeapon(weaponId) == false).
    template <class HasFn>
    size_t Missing(HasFn hasWeapon,
                   WeaponSyncPolicy::WeaponGrantMsg out[WeaponSyncPolicy::kSlotCount]) const {
        size_t n = 0;
        for (const auto& s : slots_) {
            if (s.weaponId == 0u || s.ammo == 0u || hasWeapon(s.weaponId)) continue;
            out[n++] = {s.weaponId, s.ammo, false};
        }
        return n;
    }

private:
    WeaponSyncPolicy::SlotSnapshot slots_[WeaponSyncPolicy::kSlotCount]{};
};

} // namespace gciv::policy
