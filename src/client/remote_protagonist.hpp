#pragma once

#include "ce_player_factory.hpp"
#include "../shared/remote_protagonist_policy.hpp"

#include <array>
#include <winver.h>

namespace gciv {

// Verified CE player path. Never write the player table or fabricate an
// info object. Only the game knows how to allocate the player wardrobe.
class RemoteProtagonist : private CePlayerFactory {
    using Policy = policy::RemoteProtagonistPolicy;
    using Slots = Policy::Slots;
    static constexpr const char* kReservation = "GCIV_PARKED_PROTAGONIST";
    static_assert(iv::Models::PLAYER_NIKO == Policy::kPlayer);

public:
    bool Parked() const { return parked_; }
    // Our player lost to a loading save blocks only until the game has emptied the slot.
    bool Blocked() {
        if (lost_) ForgetReleased();
        return blocked_ || recoveryPending_;
    }
    iv::Ped ReservedPed() const { return ped_; }

    iv::Ped Fail(const char* why) {
        blocked_ = true;
        GCIV_LOG("RemoteProtagonist: fallback (%s)", why);
        return 0;
    }

    // Called every playable tick; the first one takes over the player of the old DLL, even offline or with the option
    // newly disabled. Never assume the old DLL managed to hide its player.
    void Recover() {
        if (!recoveryPending_) {
            // A hidden player is lost to a loading save as well: nobody else would notice until he is needed.
            if (parked_ || lost_) ForgetReleased();
            return;
        }
        char state[80]{};
        Policy::Reservation saved;
        const auto n = GetEnvironmentVariableA(kReservation, state, sizeof(state));
        if (!n || n >= sizeof(state) || !saved.Parse(state, GetCurrentProcessId())) {
            recoveryPending_ = false;
            return;
        }
        const auto& hooks = IVHooks::Instance();
        const int episode = hooks.GetCurrentEpisodeMemory(-1);
        if (hooks.IsLoadscreenShown() || episode < 0 || !iv::IsScreenFadedIn()) return;
        const auto local = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(local) || iv::GetPlayerId() != 0) return;

        // Avoid scanning the executable every frame while the local links settle.
        const auto now = GetTickCount();
        if (retryAt_ && static_cast<int32_t>(now - retryAt_) < 0) return;
        retryAt_ = now + 500;
        Slots slots{};
        const bool readable = (table_ || (SupportedBuild() && FindTable(local))) && Read(table_, slots);
        const auto action = saved.Inspect(readable ? &slots : nullptr, episode);
        if (action == Policy::Recovery::Wait) return;
        if (action == Policy::Recovery::Discard) {
            GCIV_LOG("RemoteProtagonist: stale reservation for ped=%d, leaving slot untouched", saved.ped);
            SetEnvironmentVariableA(kReservation, nullptr);
            recoveryPending_ = false;
            return;
        }

        // Owns verifies both links and the current handle. Never mutate an
        // unverified player, even if the saved info pointer still matches.
        if (!Owns(saved, local)) {
            if (!warned_) GCIV_LOG("RemoteProtagonist: WARNING unverified ped=%d, retrying recovery", saved.ped);
            warned_ = true;
            return;
        }
        ped_ = saved.ped;
        info_ = saved.info;
        episode_ = saved.episode;
        if (episode != episode_)
            GCIV_LOG("RemoteProtagonist: WARNING episode changed %d -> %d, parking only", episode_, episode);
        GCIV_LOG("RemoteProtagonist: recovered slot=1 ped=%d episode=%d", ped_, episode_);
        Park(ped_);
        recoveryPending_ = !parked_;
    }

    iv::Ped Spawn(iv::Ped local, int episode, float x, float y, float z) {
        ForgetReleased();
        if (Blocked()) return 0;
        // A tick fault must not retry a partially completed creation.
        blocked_ = true;
        if (!table_ && !SupportedBuild()) return Fail("expected GTAIV.exe 1.2.0.43 or .59");
        if (!table_ && !FindTable(local)) return Fail("player table not verified");
        Slots slots{};
        if (!Read(table_, slots) || iv::GetPlayerId() != 0 || iv::GetLocalPlayerPed() != local ||
            !Linked(local, slots[0], 0)) return Fail("local slot mismatch");
        const auto action = Policy::SelectSlot(slots, ped_ != 0, parked_, info_, episode_, episode);
        if (action == Policy::SlotAction::Reject) return Fail("occupied or changed slot");
        if (!ResolveGroups()) return Fail("CE player group signatures unavailable");
        if (!PreparePad(table_, local)) return Fail("neutral pad unavailable, check ASI version and CE signatures");
        if (action == Policy::SlotAction::Reuse) {
            if (!Owns(ped_, local) || !BindPad(table_, local, ped_, info_))
                return Fail("parked player identity or pad mismatch");
        } else {
            if (!Resolve(table_)) return Fail("CE player factory or pools unavailable");
            if (!Read(table_, slots) || !Linked(local, slots[0], 0) || iv::GetPlayerId() != 0 ||
                Policy::SelectSlot(slots, false, false, 0, -1, episode) != Policy::SlotAction::Create)
                return Fail("slot changed before creation");
            const uintptr_t original = slots[0];
            GCIV_LOG("RemoteProtagonist: requesting slot=1 episode=%d local=%d", episode, local);
            const auto obj = Construct();
            if (!obj || !Read(table_, slots) || slots[0] != original || !slots[1] ||
                slots[1] == original || iv::GetPlayerId() != 0 || !Linked(local, original, 0))
                return Fail("factory did not produce an independent slot");
            iv::Ped candidate = 0;
            iv::GetPlayerChar(Policy::kSlot, &candidate);
            if (!Policy::Independent(iv::GetPlayerId(), Policy::kSlot, local, iv::GetLocalPlayerPed(),
                                     candidate, original, slots[1]) ||
                reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(candidate)) != obj ||
                !Linked(candidate, slots[1], Policy::kSlot))
                return Fail("player identity mismatch");
            ped_ = candidate;
            info_ = slots[1];
            episode_ = episode;
            // Supply a pad as soon as both links are verified. Even a
            // parked player needs one if the placement checks below fail.
            const bool bound = BindPad(table_, local, ped_, info_);
            iv::SetPlayerControl(Policy::kSlot, false);
            if (!bound || !Owns(ped_, local) || !AddToWorld(local, obj, x, y, z) || !Owns(ped_, local)) {
                // The slot exists now: never leave a half-placed player visible in the world.
                Park(ped_);
                return Fail("controller or placement check failed");
            }
        }
        const auto remote = reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(ped_));
        if (!EnsureGroup(local, remote, info_) || !Owns(ped_, local)) {
            Park(ped_);
            return Fail("player group verification failed");
        }

        uint32_t model = 0;
        iv::GetCharModel(ped_, &model);
        if (model != Policy::kPlayer || iv::IsCharDead(ped_) || !iv::IsPlayerControlOn(0)) {
            Park(ped_);
            return Fail("unexpected player model, health or local control");
        }
        if (!Remember()) {
            Park(ped_);
            return Fail("could not retain slot across reload");
        }
        GCIV_LOG("RemoteProtagonist: %s slot=1 group=1 ped=%d local=%d episode=%d model=0x%08X",
                 parked_ ? "reused" : "created", ped_, local, episode, model);
        parked_ = false;
        blocked_ = false;
        return ped_;
    }

    bool Active(iv::Ped ped, iv::Ped local, int episode) const {
        if (episode != episode_ || parked_ || !Owns(ped, local) || iv::IsPlayerControlOn(Policy::kSlot))
            return false;
        uint32_t model = 0;
        iv::GetCharModel(ped, &model);
        const auto obj = reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(ped));
        return model == Policy::kPlayer && !iv::IsCharDead(ped) && GroupReady(obj, info_, Policy::kSlot);
    }

    // DELETE_PLAYER takes no slot. Never delete a player via either native.
    // Retain at most one hidden, non-colliding player until the game unloads it.
    void Park(iv::Ped ped) {
        if (!Owns(ped, iv::GetLocalPlayerPed())) {
            if (ForgetReleased()) return;
            Fail("lost ownership, leaving player untouched");
            lost_ = true;
            return;
        }
        // CE still runs player tasks while parked. Keep its reserved group
        // and registered leader intact until the engine releases the player.
        if (iv::IsPlayerControlOn(Policy::kSlot)) {
            GCIV_LOG("RemoteProtagonist: WARNING slot=1 control restored, disabling and parking ped=%d", ped);
            iv::SetPlayerControl(Policy::kSlot, false);
            if (iv::IsPlayerControlOn(Policy::kSlot)) Fail("could not disable slot 1 control");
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
        Remember();
        GCIV_LOG("RemoteProtagonist: parked slot=1 ped=%d", ped);
    }

private:
    // Loading a save makes the game throw our player away. Forget it, so that a new one can be made.
    bool ForgetReleased() {
        Slots slots{};
        if (!ped_ || !table_ || !Read(table_, slots) ||
            !Policy::Released(slots, true, Linked(ped_, info_, Policy::kSlot))) return false;
        GCIV_LOG("RemoteProtagonist: the game released slot=1 ped=%d (save loaded)", ped_);
        SetEnvironmentVariableA(kReservation, nullptr);
        ped_ = 0;
        info_ = 0;
        episode_ = -1;
        parked_ = false;
        if (lost_) blocked_ = false;
        lost_ = false;
        return true;
    }

    bool Owns(iv::Ped ped, iv::Ped local) const {
        return ped && ped == ped_ && Owns({0, static_cast<unsigned>(info_), ped, episode_}, local);
    }

    bool Owns(const Policy::Reservation& saved, iv::Ped local) const {
        Slots slots{};
        if (!Read(table_, slots) || slots[Policy::kSlot] != saved.info ||
            !Policy::Independent(iv::GetPlayerId(), Policy::kSlot, local, iv::GetLocalPlayerPed(),
                                 saved.ped, slots[0], slots[Policy::kSlot]) ||
            !Linked(local, slots[0], 0) || !Linked(saved.ped, saved.info, Policy::kSlot)) return false;
        iv::Ped current = 0;
        iv::GetPlayerChar(Policy::kSlot, &current);
        return saved.Matches(slots, local, current);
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

    bool FindTable(iv::Ped local) {
        const auto exe = GetModuleHandleW(nullptr);
        const auto hits = PatternScan::FindAll(exe, "8B 44 24 04 83 F8 1F 77 08 8B 04 85 ? ? ? ? C3");
        uintptr_t found = 0;
        Slots slots{};
        MEMORY_BASIC_INFORMATION page{};
        if (hits.size() != 1 || !Read(hits[0] + 12, found) ||
            !VirtualQuery(reinterpret_cast<void*>(found), &page, sizeof(page)) ||
            page.AllocationBase != exe || !Read(found, slots) || !Linked(local, slots[0], 0))
            found = 0;
        GCIV_LOG("RemoteProtagonist: player table candidates=%u verified=%d",
                 static_cast<unsigned>(hits.size()), found != 0);
        table_ = found;
        return found != 0;
    }

    bool Remember() const {
        char state[80]{};
        std::snprintf(state, sizeof(state), "%lu %u %d %d", GetCurrentProcessId(),
                      static_cast<unsigned>(info_), ped_, episode_);
        return SetEnvironmentVariableA(kReservation, state) != 0;
    }

    bool recoveryPending_ = true, warned_ = false;
    DWORD retryAt_ = 0;
    uintptr_t table_ = 0, info_ = 0;
    iv::Ped ped_ = 0;
    int episode_ = -1;
    bool blocked_ = false, parked_ = false, lost_ = false;
};

} // namespace gciv
