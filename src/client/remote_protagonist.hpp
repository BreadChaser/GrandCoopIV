#pragma once

#include "iv_natives.hpp"
#include "../shared/remote_protagonist_policy.hpp"

#include <array>
#include <winver.h>

namespace gciv {

// Experimental, opt-in CE path. Never write the player table or fabricate an
// info object. Only the game knows how to allocate the player wardrobe.
class RemoteProtagonist {
    using Policy = policy::RemoteProtagonistPolicy;
    using Slots = Policy::Slots;
    static constexpr uint32_t kCreatePlayer = 0x335E3951u;
    static constexpr const char* kParked = "GCIV_PARKED_PROTAGONIST";
    static_assert(iv::Models::PLAYER_NIKO == Policy::kPlayer);

public:
    bool Blocked() const { return blocked_; }
    iv::Ped ReservedPed() const { return ped_; }

    iv::Ped Fail(const char* why) {
        blocked_ = true;
        GCIV_LOG("RemoteProtagonist: fallback (%s)", why);
        return 0;
    }

    iv::Ped Spawn(iv::Ped local, int episode, float x, float y, float feetZ) {
        if (blocked_) return 0;
        // A tick fault must not retry a partially completed creation.
        blocked_ = true;
        if (!table_ && !SupportedBuild()) return Fail("expected GTAIV.exe 1.2.0.59");
        if (!table_ && !FindTable(local)) return Fail("player table not verified");
        Slots slots{};
        if (!Read(table_, slots) || iv::GetPlayerId() != 0 || iv::GetLocalPlayerPed() != local ||
            !Linked(local, slots[0])) return Fail("local slot mismatch");
        if (slots[1] && !ped_) RestoreParked(slots[1], episode);
        const auto action = Policy::SelectSlot(slots, ped_ != 0, parked_, info_, episode_, episode);
        if (action == Policy::SlotAction::Reject) return Fail("occupied or changed slot");
        if (action == Policy::SlotAction::Reuse) {
            if (!Owns(ped_, local)) return Fail("parked player identity mismatch");
        } else {
            if (!IVHooks::Instance().GetNativeHandler(kCreatePlayer)) return Fail("missing CREATE_PLAYER");
            const uintptr_t original = slots[0];
            iv::Player result = -1;
            GCIV_LOG("RemoteProtagonist: requesting slot=1 episode=%d local=%d", episode, local);
            iv::Call<void>(kCreatePlayer, Policy::kSlot, x, y, feetZ, &result);
            if (!Read(table_, slots) || slots[0] != original || !slots[1] || slots[1] == original ||
                result != Policy::kSlot || iv::GetPlayerId() != 0 || iv::GetLocalPlayerPed() != local) {
                GCIV_LOG("RemoteProtagonist: returned=%d slot0Unchanged=%d slot1Present=%d",
                         result, slots[0] == original, slots[1] != 0);
                return Fail("CREATE_PLAYER did not produce an independent slot");
            }
            iv::Ped candidate = 0;
            iv::GetPlayerChar(result, &candidate);
            if (!Policy::Independent(iv::GetPlayerId(), result, local, iv::GetLocalPlayerPed(),
                                     candidate, original, slots[1]) ||
                !Linked(candidate, slots[1]) || !Linked(local, original))
                return Fail("player identity mismatch");
            ped_ = candidate;
            info_ = slots[1];
            episode_ = episode;
        }

        uint32_t model = 0;
        iv::GetCharModel(ped_, &model);
        if (model != Policy::kPlayer || iv::IsCharDead(ped_) || !iv::IsPlayerControlOn(0)) {
            Park(ped_);
            return Fail("unexpected player model, health or local control");
        }
        GCIV_LOG("RemoteProtagonist: %s slot=1 ped=%d local=%d episode=%d model=0x%08X",
                 parked_ ? "reused" : "created", ped_, local, episode, model);
        parked_ = false;
        SetEnvironmentVariableA(kParked, nullptr);
        blocked_ = false;
        return ped_;
    }

    bool Active(iv::Ped ped, iv::Ped local, int episode) const {
        if (episode != episode_ || parked_ || !Owns(ped, local)) return false;
        uint32_t model = 0;
        iv::GetCharModel(ped, &model);
        return model == Policy::kPlayer && !iv::IsCharDead(ped);
    }

    // DELETE_PLAYER takes no slot. Never delete a player via either native.
    // Retain at most one hidden, non-colliding player until the game unloads it.
    void Park(iv::Ped ped) {
        if (!Owns(ped, iv::GetLocalPlayerPed())) {
            Fail("lost ownership, leaving player untouched");
            return;
        }
        iv::SetLoadCollisionForCharFlag(ped, false);
        if (iv::IsCharInAnyCar(ped)) {
            float x = 0, y = 0, z = 0;
            iv::GetCharCoordinates(ped, &x, &y, &z);
            iv::WarpCharFromCarToCoord(ped, x, y, z + 1.0f);
        }
        iv::ClearCharTasksImmediately(ped);
        iv::SetCharVisible(ped, false);
        iv::SetCharCollision(ped, false);
        iv::FreezeCharPosition(ped, true);
        parked_ = true;
        char state[80]{};
        std::snprintf(state, sizeof(state), "%lu %u %d %d", GetCurrentProcessId(),
                      static_cast<unsigned>(info_), ped, episode_);
        SetEnvironmentVariableA(kParked, state);
        GCIV_LOG("RemoteProtagonist: parked slot=1 ped=%d", ped);
    }

private:
    bool Owns(iv::Ped ped, iv::Ped local) const {
        Slots slots{};
        if (!ped || ped != ped_ || !Read(table_, slots) || slots[1] != info_ ||
            !Policy::Independent(iv::GetPlayerId(), Policy::kSlot, local, iv::GetLocalPlayerPed(),
                                 ped, slots[0], slots[1]) ||
            !Linked(local, slots[0]) || !Linked(ped, info_)) return false;
        iv::Ped current = 0;
        iv::GetPlayerChar(Policy::kSlot, &current);
        return current == ped;
    }

    static bool SupportedBuild() {
        wchar_t path[MAX_PATH]{};
        const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (!n || n >= MAX_PATH) return false;
        const DWORD size = GetFileVersionInfoSizeW(path, nullptr);
        if (!size || size > 1024 * 1024) return false;
        std::vector<uint8_t> data(size);
        void* block = nullptr;
        UINT bytes = 0;
        if (!GetFileVersionInfoW(path, 0, size, data.data()) ||
            !VerQueryValueW(data.data(), L"\\", &block, &bytes) || bytes < sizeof(VS_FIXEDFILEINFO))
            return false;
        const auto* version = static_cast<const VS_FIXEDFILEINFO*>(block);
        // The Steam CE 1.2.0.59 executable still reports FileVersion 1.2.0.43.
        return version->dwFileVersionMS == MAKELONG(2, 1) &&
               (version->dwFileVersionLS == MAKELONG(59, 0) || version->dwFileVersionLS == MAKELONG(43, 0));
    }

    template<typename T>
    static bool Read(uintptr_t address, T& value) {
        return address >= 0x10000u &&
               ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                                 &value, sizeof(value), nullptr) != 0;
    }

    // Legacy CPed +0x228 and CPlayerInfo +0x58c may differ on CE. Accept
    // only reciprocal live pointers in those neighborhoods, never call a match.
    static bool Linked(iv::Ped ped, uintptr_t info) {
        const auto obj = reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(ped));
        if (!obj || !info || !iv::DoesCharExist(ped)) return false;
        std::array<uintptr_t, 16> fields{};
        std::array<uintptr_t, 32> links{};
        return Read(obj + 0x200u, fields) && std::count(fields.begin(), fields.end(), info) == 1 &&
               Read(info + 0x540u, links) && std::count(links.begin(), links.end(), obj) == 1;
    }

    bool FindTable(iv::Ped local) {
        const auto exe = GetModuleHandleW(nullptr);
        const auto hits = PatternScan::FindAll(exe, "8B 44 24 04 83 F8 1F 77 08 8B 04 85 ? ? ? ? C3");
        uintptr_t found = 0;
        for (const auto addr : hits) {
            uintptr_t table = 0;
            Slots slots{};
            MEMORY_BASIC_INFORMATION page{};
            if (!Read(addr + 12, table) || !VirtualQuery(reinterpret_cast<void*>(table), &page, sizeof(page)) ||
                page.AllocationBase != exe || !Read(table, slots) || !Linked(local, slots[0])) continue;
            if (found && found != table) return false;
            found = table;
        }
        GCIV_LOG("RemoteProtagonist: player table candidates=%u verified=%d",
                 static_cast<unsigned>(hits.size()), found != 0);
        table_ = found;
        return found != 0;
    }

    void RestoreParked(uintptr_t info, int episode) {
        char state[80]{};
        unsigned long pid = 0;
        unsigned saved = 0;
        int ped = 0, ep = -1;
        const auto n = GetEnvironmentVariableA(kParked, state, sizeof(state));
        if (!n || n >= sizeof(state) || std::sscanf(state, "%lu %u %d %d", &pid, &saved, &ped, &ep) != 4 ||
            pid != GetCurrentProcessId() || saved != info || episode != ep || !Linked(ped, info)) return;
        ped_ = ped;
        info_ = info;
        episode_ = ep;
        parked_ = true;
    }

    uintptr_t table_ = 0, info_ = 0;
    iv::Ped ped_ = 0;
    int episode_ = -1;
    bool blocked_ = false, parked_ = false;
};

} // namespace gciv
