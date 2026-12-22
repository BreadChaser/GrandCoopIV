#pragma once

#include "iv_natives.hpp"
#include "loadout_persist.hpp"
#include "net_client.hpp"
#include "weapon_sync_helper.hpp"
#include "../shared/persist_policy.hpp"
#include "../shared/protocol.hpp"
#include "../shared/ped_regroup_policy.hpp"
#include "../shared/remote_roster_policy.hpp"
#include "../shared/remote_protagonist_policy.hpp"
#include "../shared/sync_policies.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>

namespace gciv {

struct CharPreset {
    const char* name;
    uint8_t     gender; // 0 = Male, 1 = Female
    uint8_t     compDraw[11];
    uint8_t     compTex[11];
    int8_t      propDraw[3];
    uint8_t     propTex[3];
};

// Component slot labels matching GTA IV M_Y_MULTIPLAYER / F_Y_MULTIPLAYER
inline constexpr const char* kComponentNames[11] = {
    "Head", "Upper", "Lower", "Accs", "Hands",
    "Feet", "Jacket", "Hair", "Suse", "Teeth", "Face"
};

inline constexpr const char* kPropNames[3] = {
    "Hat", "Glasses", "Ears"
};

// 5 Male + 5 Female Liberty City Multiplayer presets
inline constexpr CharPreset kMalePresets[5] = {
    { "Broker Street",  0, { 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { -1, -1, -1 }, { 0, 0, 0 } },
    { "Algonquin Suit", 0, { 1, 3, 2, 1, 0, 1, 1, 2, 0, 0, 0 }, { 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0 }, { -1,  0, -1 }, { 0, 0, 0 } },
    { "Bohan Biker",    0, { 2, 4, 1, 0, 1, 2, 0, 0, 0, 0, 0 }, { 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0 }, {  1,  1, -1 }, { 0, 0, 0 } },
    { "Alderney Merc",  0, { 3, 2, 3, 1, 1, 1, 1, 3, 0, 0, 0 }, { 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, {  0,  0, -1 }, { 0, 0, 0 } },
    { "Dukes Hoodie",   0, { 4, 5, 0, 0, 0, 0, 0, 2, 0, 0, 0 }, { 0, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0 }, {  2, -1, -1 }, { 0, 0, 0 } },
};

inline constexpr CharPreset kFemalePresets[5] = {
    { "Star Junction",  1, { 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { -1, -1, -1 }, { 0, 0, 0 } },
    { "Hove Beach",     1, { 1, 2, 1, 1, 0, 1, 0, 2, 0, 0, 0 }, { 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0 }, { -1,  0, -1 }, { 0, 0, 0 } },
    { "Midtown Chic",   1, { 2, 3, 2, 0, 0, 1, 1, 3, 0, 0, 0 }, { 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0 }, {  0,  0, -1 }, { 0, 0, 0 } },
    { "Boabo Racer",    1, { 3, 4, 1, 0, 1, 2, 0, 0, 0, 0, 0 }, { 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, {  1,  1, -1 }, { 0, 0, 0 } },
    { "Bohan Crew",     1, { 4, 0, 3, 1, 0, 0, 0, 2, 0, 0, 0 }, { 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { -1, -1,  0 }, { 0, 0, 0 } },
};

class CharStudio {
public:
    using ToastFn = std::function<void(const std::string&)>;

    CharStudio() {
        ResetToDefaultProfile();
    }

    void SetToastCallback(ToastFn fn) { toastFn_ = std::move(fn); }

    void ResetToDefaultProfile() {
        std::memset(&localProfile_, 0, sizeof(localProfile_));
        localProfile_.enabled = 0;
        localProfile_.gender  = 0;
        localProfile_.propDraw[0] = -1;
        localProfile_.propDraw[1] = -1;
        localProfile_.propDraw[2] = -1;
    }

    static uint32_t ModelHashForProfile(const CharProfilePayload& prof, int32_t episode) {
        if (!prof.enabled) {
            return iv::Models::StoryProtagonistForEpisode(episode);
        }
        return (prof.gender == 1) ? iv::Models::MultiplayerFemale() : iv::Models::MultiplayerMale();
    }

    static uint32_t ComputeProfileHash(const CharProfilePayload& p) {
        // FNV-1a over variation bytes (excluding playerId)
        uint32_t h = 2166136261u;
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&p.enabled);
        size_t len = sizeof(CharProfilePayload) - offsetof(CharProfilePayload, enabled);
        for (size_t i = 0; i < len; ++i) {
            h ^= bytes[i];
            h *= 16777619u;
        }
        return h;
    }

    // Safely applies component variations & props to any existing ped (clamped to valid game counts)
    static void ApplyProfileToPed(iv::Ped ped, const CharProfilePayload& prof) {
        if (!iv::DoesCharExist(ped) || !prof.enabled) return;

        for (uint32_t comp = 0; comp < 11; ++comp) {
            uint32_t maxDraw = iv::GetNumberOfCharDrawableVariations(ped, comp);
            if (maxDraw == 0) continue;
            uint32_t d = static_cast<uint32_t>(prof.compDraw[comp]) % maxDraw;
            uint32_t maxTex = iv::GetNumberOfCharTextureVariations(ped, comp, d);
            uint32_t t = (maxTex > 0) ? (static_cast<uint32_t>(prof.compTex[comp]) % maxTex) : 0;
            iv::SetCharComponentVariation(ped, comp, d, t);
        }

        for (uint32_t prop = 0; prop < 3; ++prop) {
            if (prof.propDraw[prop] < 0) {
                iv::ClearCharProp(ped, prop);
            } else {
                uint32_t idx = static_cast<uint32_t>(prof.propDraw[prop]);
                uint32_t tex = static_cast<uint32_t>(prof.propTex[prop]);
                iv::SetCharPropIndex(ped, prop, idx);
                if (tex > 0) {
                    iv::SetCharPropIndexTexture(ped, prop, idx, tex);
                }
            }
        }
    }

    // Host enforcement gate for F6 studio UI
    bool CanOpenStudio(bool isConnected, bool isHost) {
        if (isConnected && isHost) {
            Notify("Mission Host must play as Story Protagonist. Custom MP characters are for Co-op Partners.");
            return false;
        }
        return true;
    }

    void OnConnected(NetClient& net) {
        // Request saved profile + all peers' active profiles from server
        uint8_t dummy = 0;
        net.SendReliable(MsgType::CharProfileReq, &dummy, sizeof(dummy));
        lastKnownIsHost_ = net.IsHost();
        if (net.IsHost()) {
            // Host MUST stay Story Protagonist, but avoid redundant RequestModel/MarkNoLongerNeeded when already on it
            uint32_t storyModel = iv::Models::StoryProtagonistForEpisode(IVHooks::Instance().GetCurrentEpisodeMemory());
            iv::Ped me = iv::GetLocalPlayerPed();
            uint32_t curModel = 0;
            if (iv::DoesCharExist(me)) {
                iv::GetCharModel(me, &curModel);
            }
            if (curModel != storyModel) {
                QueueLocalModelChange(storyModel, false);
            }
        }
    }

    void OnDisconnected() {
        roomSwap_ = {};
        remoteProfiles_.clear();
        remoteProfileVersions_.clear();
        if (pendingModelHash_ != 0) {
            iv::MarkModelAsNoLongerNeeded(pendingModelHash_);
            pendingModelHash_ = 0;
        }
        pendingApplyVariations_ = false;
        modelRetryAfterMs_ = 0;
        cutsceneLocked_ = false;
        needsProfileBroadcast_ = false;
        needsHostWardrobeBroadcast_ = false;
        hostWardrobe_ = {};
        lastHostWardrobePollMs_ = 0;
        outfitDebounce_.Reset();
        watchedPed_ = 0;
        reapply_ = false;
    }

    void OnPeerJoined(bool isHost) {
        if (isHost) {
            needsHostWardrobeBroadcast_ = true;
        } else if (localProfile_.enabled) {
            needsProfileBroadcast_ = true;
        }
    }

    void ReceiveHostWardrobe(const char* hex, uint32_t sender, uint32_t seq, const NetClient& net) {
        hostWardrobe_.Receive(hex, sender, net.GetHostPlayerId(), net.GetHostSinceSequence(),
                              seq, IVHooks::Instance().GetCurrentEpisodeMemory());
    }

    void ApplyHostWardrobeToLocalPed() const {
        const int ep = IVHooks::Instance().GetCurrentEpisodeMemory();
        if (hostWardrobe_.Pending(hostWardrobe_.owner, ep, 0)) ApplyWardrobe(iv::GetLocalPlayerPed());
    }

    void ApplyRemoteWardrobe(iv::Ped ped, uint32_t host, int episode, uint32_t& applied) const {
        if (hostWardrobe_.Pending(host, episode, applied) && ped != iv::GetLocalPlayerPed() &&
            ApplyWardrobe(ped)) {
            applied = hostWardrobe_.version;
            GCIV_LOG("RemoteProtagonist: wardrobe applied ped=%d version=%u", ped, applied);
        }
    }

    // Automatically enforces Story Protagonist on Partner -> Host and restores custom MP on Host -> Partner
    void OnRoleChanged(bool nowHost, uint32_t hostId) {
        if (hostWardrobe_.owner && hostWardrobe_.owner != hostId) hostWardrobe_ = {};
        if (nowHost == lastKnownIsHost_) return;
        lastKnownIsHost_ = nowHost;
        hostWardrobe_ = {};
        needsHostWardrobeBroadcast_ = nowHost;
        int32_t ep = IVHooks::Instance().GetCurrentEpisodeMemory();

        if (nowHost) {
            GCIV_LOG("CharStudio: Became Host -> restoring Story Protagonist (keeping custom MP profile saved)");
            QueueLocalModelChange(iv::Models::StoryProtagonistForEpisode(ep), false);
            Notify("Host role active: Story Protagonist restored for mission compatibility.");
        } else {
            if (localProfile_.enabled) {
                GCIV_LOG("CharStudio: Became Partner -> re-applying saved custom MP character");
                QueueLocalModelChange(ModelHashForProfile(localProfile_, ep), true);
            }
        }
    }

    void OnProfileData(const CharProfilePayload& payload, uint32_t localPlayerId, bool isHost, bool resumed) {
        if (payload.playerId == 0 || payload.playerId == localPlayerId) {
            localProfile_ = payload;
            localProfile_.playerId = 0;
            // The live Partner is still wearing this outfit. The regular
            // audit below repairs an actual model mismatch when safe.
            if (!isHost && !resumed && localProfile_.enabled) {
                int32_t ep = IVHooks::Instance().GetCurrentEpisodeMemory();
                QueueLocalModelChange(ModelHashForProfile(localProfile_, ep), true);
                // Re-broadcast our loaded profile so already-connected Host/peers immediately
                // see our saved clothes without requiring a manual F6 Save & Sync.
                needsProfileBroadcast_ = true;
            }
        } else {
            remoteProfiles_[payload.playerId] = payload;
            remoteProfileVersions_[payload.playerId]++;
        }
    }

    void RemoveRemoteProfile(uint32_t playerId) {
        remoteProfiles_.erase(playerId);
        remoteProfileVersions_.erase(playerId);
    }

    const CharProfilePayload* GetRemoteProfile(uint32_t playerId, uint32_t* outVersion = nullptr) const {
        auto it = remoteProfiles_.find(playerId);
        if (it == remoteProfiles_.end()) return nullptr;
        if (outVersion) {
            auto vit = remoteProfileVersions_.find(playerId);
            *outVersion = (vit != remoteProfileVersions_.end()) ? vit->second : 0;
        }
        return &it->second;
    }

    // Editing helpers (Partner Studio UI)
    void SetUseStoryProtagonist() {
        localProfile_.enabled = 0;
        int32_t ep = IVHooks::Instance().GetCurrentEpisodeMemory();
        QueueLocalModelChange(iv::Models::StoryProtagonistForEpisode(ep), false);
    }

    void SetGender(uint8_t gender) {
        localProfile_.enabled = 1;
        localProfile_.gender  = (gender ? 1 : 0);
        int32_t ep = IVHooks::Instance().GetCurrentEpisodeMemory();
        QueueLocalModelChange(ModelHashForProfile(localProfile_, ep), true);
    }

    void ApplyPreset(int idx) {
        const CharPreset& p = (localProfile_.gender == 1)
            ? kFemalePresets[std::clamp(idx, 0, 4)]
            : kMalePresets[std::clamp(idx, 0, 4)];
        localProfile_.enabled = 1;
        localProfile_.gender  = p.gender;
        std::memcpy(localProfile_.compDraw, p.compDraw, sizeof(localProfile_.compDraw));
        std::memcpy(localProfile_.compTex,  p.compTex,  sizeof(localProfile_.compTex));
        std::memcpy(localProfile_.propDraw, p.propDraw, sizeof(localProfile_.propDraw));
        std::memcpy(localProfile_.propTex,  p.propTex,  sizeof(localProfile_.propTex));
        int32_t ep = IVHooks::Instance().GetCurrentEpisodeMemory();
        QueueLocalModelChange(ModelHashForProfile(localProfile_, ep), true);
    }

    void Randomize() {
        localProfile_.enabled = 1;
        uint32_t seed = GetTickCount() ^ 0x5A3C91E7u;
        auto nextRand = [&seed]() -> uint32_t {
            seed = seed * 1664525u + 1013904223u;
            return (seed >> 8);
        };

        iv::Ped me = iv::GetLocalPlayerPed();
        bool onMpModel = false;
        if (iv::DoesCharExist(me)) {
            uint32_t curModel = 0;
            iv::GetCharModel(me, &curModel);
            onMpModel = (curModel == ModelHashForProfile(localProfile_, 0));
        }

        for (int c = 0; c < 11; ++c) {
            uint32_t maxD = onMpModel ? iv::GetNumberOfCharDrawableVariations(me, c) : 6u;
            if (maxD == 0) maxD = 1;
            uint32_t d = nextRand() % maxD;
            uint32_t maxT = onMpModel ? iv::GetNumberOfCharTextureVariations(me, c, d) : 4u;
            if (maxT == 0) maxT = 1;
            localProfile_.compDraw[c] = static_cast<uint8_t>(d);
            localProfile_.compTex[c]  = static_cast<uint8_t>(nextRand() % maxT);
        }
        for (int p = 0; p < 3; ++p) {
            localProfile_.propDraw[p] = ((nextRand() % 3) == 0) ? static_cast<int8_t>(nextRand() % 4) : -1;
            localProfile_.propTex[p]  = static_cast<uint8_t>(nextRand() % 3);
        }

        int32_t ep = IVHooks::Instance().GetCurrentEpisodeMemory();
        QueueLocalModelChange(ModelHashForProfile(localProfile_, ep), true);
    }

    void StepComponentDrawable(int comp, int delta) {
        if (comp < 0 || comp >= 11) return;
        localProfile_.enabled = 1;
        iv::Ped me = iv::GetLocalPlayerPed();
        int maxD = 8;
        if (iv::DoesCharExist(me)) {
            uint32_t n = iv::GetNumberOfCharDrawableVariations(me, static_cast<uint32_t>(comp));
            if (n > 0) maxD = static_cast<int>(n);
        }
        int cur = static_cast<int>(localProfile_.compDraw[comp]) + delta;
        cur = ((cur % maxD) + maxD) % maxD;
        localProfile_.compDraw[comp] = static_cast<uint8_t>(cur);
        localProfile_.compTex[comp]  = 0;
        ApplyLiveToLocal();
    }

    void StepComponentTexture(int comp, int delta) {
        if (comp < 0 || comp >= 11) return;
        localProfile_.enabled = 1;
        iv::Ped me = iv::GetLocalPlayerPed();
        int maxT = 6;
        if (iv::DoesCharExist(me)) {
            uint32_t n = iv::GetNumberOfCharTextureVariations(me, static_cast<uint32_t>(comp), localProfile_.compDraw[comp]);
            if (n > 0) maxT = static_cast<int>(n);
        }
        int cur = static_cast<int>(localProfile_.compTex[comp]) + delta;
        cur = ((cur % maxT) + maxT) % maxT;
        localProfile_.compTex[comp] = static_cast<uint8_t>(cur);
        ApplyLiveToLocal();
    }

    void StepProp(int prop, int delta) {
        if (prop < 0 || prop >= 3) return;
        localProfile_.enabled = 1;
        // Range: -1 (None) .. 7
        int cur = static_cast<int>(localProfile_.propDraw[prop]) + delta;
        if (cur < -1) cur = 7;
        if (cur > 7)  cur = -1;
        localProfile_.propDraw[prop] = static_cast<int8_t>(cur);
        localProfile_.propTex[prop]  = 0;
        ApplyLiveToLocal();
    }

    void SaveAndSync(NetClient& net) {
        if (net.IsHost()) {
            Notify("Mission Host must play as Story Protagonist.");
            return;
        }
        if (net.IsConnected()) {
            CharProfilePayload out = localProfile_;
            out.playerId = 0;
            net.SendReliable(MsgType::CharProfileSave, out);
            Notify("Character profile saved & synced!");
        } else {
            Notify("Character updated locally (connect to sync).");
        }
    }

    void SetCutsceneLock(bool locked) { cutsceneLocked_ = locked; }

    void RestoreLocalProfileAfterCutscene() {
        cutsceneLocked_ = false;
        if (!lastKnownIsHost_ && localProfile_.enabled) {
            int32_t ep = IVHooks::Instance().GetCurrentEpisodeMemory();
            QueueLocalModelChange(ModelHashForProfile(localProfile_, ep), true);
        }
    }

    // Per-frame non-blocking model streaming + Host protagonist enforcement
    void Tick(uint32_t nowMs, bool isConnected, bool isHost, bool cutsceneActive = false, NetClient* net = nullptr) {
        // Partner: automatically broadcast saved custom MP outfit on load / peer join
        if (isConnected && !isHost && net && needsProfileBroadcast_ && localProfile_.enabled) {
            needsProfileBroadcast_ = false;
            CharProfilePayload out = localProfile_;
            out.playerId = 0;
            net->SendReliable(MsgType::CharProfileSave, out);
        }

        if (isConnected && isHost && net) PollHostWardrobe(nowMs, *net);

        if (cutsceneActive || cutsceneLocked_ || pendingModelHash_ != 0) lastDisturbanceMs_ = nowMs ? nowMs : 1u;
        if (isConnected && !isHost && net && localProfile_.enabled) {
            WatchWornOutfit(nowMs, cutsceneActive, *net);
        }

        if (roomSwap_.ped) CheckReplacementRoom(nowMs, isConnected && !isHost && !cutsceneActive && !cutsceneLocked_);
        if (cutsceneLocked_) return;
        if (isConnected) {
            OnRoleChanged(isHost, net ? net->GetHostPlayerId() : 0);
        }

        // Extra safety: if Host somehow switched off Story Protagonist, restore it
        if (isConnected && isHost && pendingModelHash_ == 0 && (nowMs - lastHostAuditMs_ >= 2000)) {
            lastHostAuditMs_ = nowMs;
            iv::Ped me = iv::GetLocalPlayerPed();
            if (iv::DoesCharExist(me)) {
                uint32_t cur = 0;
                iv::GetCharModel(me, &cur);
                uint32_t storyModel = iv::Models::StoryProtagonistForEpisode(IVHooks::Instance().GetCurrentEpisodeMemory());
                if (cur == iv::Models::MultiplayerMale() || cur == iv::Models::MultiplayerFemale()) {
                    QueueLocalModelChange(storyModel, false);
                }
            }
        }

        // Partner safety audit: if Partner reverted to story protagonist (e.g. after cutscene
        // restore timed out under ped-pool pressure), retry restoring their co-op character
        // ONLY when fully faded in with live player control (never during fresh-game intro)!
        if (isConnected && !isHost && !cutsceneActive && localProfile_.enabled &&
            pendingModelHash_ == 0 &&
            (modelRetryAfterMs_ == 0 || static_cast<int32_t>(nowMs - modelRetryAfterMs_) >= 0) &&
            (nowMs - lastPartnerAuditMs_ >= 3000u)) {
            lastPartnerAuditMs_ = nowMs;
            iv::Ped me = iv::GetLocalPlayerPed();
            if (policy::LocalGameplaySafetyPolicy::CanSwapLocalPlayerModel(
                    iv::DoesCharExist(me),
                    iv::DoesCharExist(me) ? iv::IsCharDead(me) : true,
                    iv::DoesCharExist(me) ? iv::IsCharInAnyCar(me) : false,
                    cutsceneActive,
                    IVHooks::Instance().IsLoadscreenShown(),
                    iv::IsScreenFadedIn(),
                    iv::IsPlayerControlOn(iv::GetPlayerId()))) {
                uint32_t cur = 0;
                iv::GetCharModel(me, &cur);
                int32_t ep = IVHooks::Instance().GetCurrentEpisodeMemory();
                uint32_t targetModel = ModelHashForProfile(localProfile_, ep);
                if (targetModel != 0 && cur != targetModel) {
                    QueueLocalModelChange(targetModel, true);
                }
            }
        }

        ApplyPendingModel(nowMs, isConnected && !isHost, cutsceneActive);
    }

    // The local player wears his own co-op character (or has none to change to).
    bool WearsOwnBody() const {
        if (lastKnownIsHost_ || !localProfile_.enabled) return true;
        uint32_t model = 0;
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (iv::DoesCharExist(me)) iv::GetCharModel(me, &model);
        return model == ModelHashForProfile(localProfile_, IVHooks::Instance().GetCurrentEpisodeMemory());
    }

    bool HasPendingModelLoad() const { return pendingModelHash_ != 0; }
    // Time since the last model swap, cutscene or pending swap (a huge value when none yet).
    uint32_t MsSinceDisturbance(uint32_t nowMs) const {
        return lastDisturbanceMs_ == 0 ? 0x7FFFFFFFu : nowMs - lastDisturbanceMs_;
    }
    const CharProfilePayload& GetLocalProfile() const { return localProfile_; }

private:
    void ApplyPendingModel(uint32_t nowMs, bool partner, bool cutsceneActive) {
        if (pendingModelHash_ == 0) return;

        // Avoid swapping player model while inside a vehicle, dead, faded out, lacking
        // player control, loading, or in any cutscene (prevents CDrawPlayerDC 0x008DBF46 CTD);
        // release the streaming ref immediately so m_y_multiplayer isn't pinned while blocked.
        iv::Ped me = iv::GetLocalPlayerPed();
        const bool pedExists = iv::DoesCharExist(me);
        if (!policy::LocalGameplaySafetyPolicy::CanSwapLocalPlayerModel(
                pedExists,
                pedExists ? iv::IsCharDead(me) : true,
                pedExists ? iv::IsCharInAnyCar(me) : false,
                cutsceneActive,
                IVHooks::Instance().IsLoadscreenShown(),
                iv::IsScreenFadedIn(),
                iv::IsPlayerControlOn(iv::GetPlayerId()))) {
            iv::MarkModelAsNoLongerNeeded(pendingModelHash_);
            pendingModelHash_ = 0;
            return;
        }

        if (!iv::IsModelInCdimage(pendingModelHash_)) {
            GCIV_LOG("CharStudio: Model 0x%08X not in CD image", pendingModelHash_);
            iv::MarkModelAsNoLongerNeeded(pendingModelHash_);
            pendingModelHash_ = 0;
            return;
        }

        if (!iv::HasModelLoaded(pendingModelHash_)) {
            if (static_cast<int32_t>(nowMs - modelRequestMs_) > 15000) {
                GCIV_LOG("CharStudio: Model 0x%08X load timed out (15s) -> scheduling retry in 4s", pendingModelHash_);
                iv::MarkModelAsNoLongerNeeded(pendingModelHash_);
                pendingModelHash_ = 0;
                modelRetryAfterMs_ = nowMs + 4000u;
                return;
            }
            // Do NOT re-call RequestModel in a loop: GTA IV registers a CScriptEntities ref per
            // active .sco thread, which leaks STRFLAG_MISSION_REQUIRED across script switches.
            return;
        }

        uint32_t curModel = 0;
        iv::GetCharModel(me, &curModel);
        if (curModel != pendingModelHash_) {
            // Preserve all 8 weapon slots + active weapon + armor across model swap
            PedWeaponSnapshot wepSnap{};
            SnapshotPedWeapons(me, wepSnap);
            uint32_t curArmour = 0;
            iv::GetCharArmour(me, &curArmour);

            policy::ModelSwapRoom room{};
            if (partner) {
                iv::GetInteriorFromChar(me, &room.interior);
                if (room.interior) {
                    room.key = iv::GetCharRoomKey(me);
                    iv::GetCharCoordinates(me, &room.x, &room.y, &room.z);
                }
            }
            iv::ChangePlayerModel(iv::GetPlayerId(), pendingModelHash_);
            lastDisturbanceMs_ = nowMs ? nowMs : 1u;
            me = iv::GetLocalPlayerPed();
            if (iv::DoesCharExist(me)) {
                if (room.key) roomSwap_ = {me, nowMs, room, 0};
                if (curArmour > 0) iv::AddArmourToChar(me, curArmour);
                RestorePedWeapons(me, wepSnap);
            }
        }

        if (pendingApplyVariations_ && iv::DoesCharExist(me)) {
            ApplyProfileToPed(me, localProfile_);
        }

        iv::MarkModelAsNoLongerNeeded(pendingModelHash_);
        pendingModelHash_ = 0;
        pendingApplyVariations_ = false;
        modelRetryAfterMs_ = 0;
    }

    struct PendingRoom {
        iv::Ped ped = 0;
        uint32_t started = 0;
        policy::ModelSwapRoom saved{};
        uint32_t verifyKey = 0;
    } roomSwap_;

    void CheckReplacementRoom(uint32_t nowMs, bool partnerGameplay) {
        auto pending = roomSwap_;
        roomSwap_ = {};
        const auto ped = pending.ped;
        if (!partnerGameplay || nowMs - pending.started > 500u ||
            iv::GetLocalPlayerPed() != ped || !iv::DoesCharExist(ped) ||
            iv::IsCharDead(ped) || iv::IsCharInAnyCar(ped) || IVHooks::Instance().IsLoadscreenShown() ||
            !iv::IsScreenFadedIn() || !iv::IsPlayerControlOn(iv::GetPlayerId())) return;
        uint32_t interior = 0;
        iv::GetInteriorFromChar(ped, &interior);
        const uint32_t key = iv::GetCharRoomKey(ped);
        if (pending.verifyKey) {
            GCIV_LOG("CharStudio: replacement room expected=%08X actual=%08X interior=%u",
                     pending.verifyKey, key, interior);
            return;
        }
        float x = 0, y = 0, z = 0;
        iv::GetCharCoordinates(ped, &x, &y, &z);
        uint32_t lookup = 0;
        iv::GetInteriorAtCoords(x, y, z, &lookup);
        const auto repair = pending.saved.TakeRepair(partnerGameplay, interior, key, lookup, x, y, z);
        if (!repair) return;
        iv::SetCharRoomKey(ped, repair);
        roomSwap_ = {ped, nowMs, {}, repair};
    }

    void QueueLocalModelChange(uint32_t modelHash, bool applyVariations) {
        if (modelHash == 0) return;
        if (pendingModelHash_ == modelHash) {
            pendingApplyVariations_ = pendingApplyVariations_ || applyVariations;
            return;
        }
        if (pendingModelHash_ != 0) {
            iv::MarkModelAsNoLongerNeeded(pendingModelHash_);
        }
        uint32_t now = GetTickCount();
        pendingModelHash_       = modelHash;
        pendingApplyVariations_ = applyVariations;
        modelRequestMs_         = now;
        iv::RequestModel(modelHash);
    }

    // Partner: picks up outfit changes made outside the F6 studio (clothing stores, scripts) by
    // comparing the worn components with the profile. A change that stays put is stored in the
    // profile and sent like a studio save, so the server keeps it and the Host sees it.
    // Props have no readable native, so they stay as the profile has them.
    void WatchWornOutfit(uint32_t nowMs, bool cutsceneActive, NetClient& net) {
        if (lastOutfitPollMs_ != 0 && static_cast<int32_t>(nowMs - lastOutfitPollMs_) < 500) return;
        lastOutfitPollMs_ = nowMs ? nowMs : 1u;
        iv::Ped me = iv::GetLocalPlayerPed();
        const auto in = ReadPersistInputs(me, net.IsConnected(), net.IsHost(), cutsceneActive,
                                          pendingModelHash_ != 0, MsSinceDisturbance(nowMs));
        uint32_t curModel = 0;
        if (in.pedExists) iv::GetCharModel(me, &curModel);
        const int32_t ep = IVHooks::Instance().GetCurrentEpisodeMemory();
        // A new ped (respawn, model swap) or a death resets the worn components to the model's
        // defaults. That is the game, not the Partner: put the profile back instead of saving it.
        if (in.pedExists && (me != watchedPed_ || in.dead)) {
            watchedPed_ = me;
            reapply_ = true;
        }
        const bool safe = policy::PersistSafety::SafeToReport(in) && !cutsceneLocked_ &&
                          curModel == ModelHashForProfile(localProfile_, ep);
        if (!safe) { outfitDebounce_.Update(nowMs, false, 0, 0); return; }
        if (reapply_) {
            reapply_ = false;
            ApplyProfileToPed(me, localProfile_);
            outfitDebounce_.Update(nowMs, false, 0, 0);
            return;
        }

        constexpr size_t N = policy::OutfitPolicy::kComps;
        uint8_t liveD[N], liveT[N], wantD[N], wantT[N];
        for (uint32_t c = 0; c < N; ++c) {
            liveD[c] = static_cast<uint8_t>(iv::GetCharDrawableVariation(me, c) & 0xFFu);
            liveT[c] = static_cast<uint8_t>(iv::GetCharTextureVariation(me, c) & 0xFFu);
            const uint32_t maxD = iv::GetNumberOfCharDrawableVariations(me, c);
            if (maxD == 0) { wantD[c] = liveD[c]; wantT[c] = liveT[c]; continue; } // not applicable
            wantD[c] = policy::OutfitPolicy::Wrap(localProfile_.compDraw[c], maxD);
            wantT[c] = policy::OutfitPolicy::Wrap(localProfile_.compTex[c],
                                                  iv::GetNumberOfCharTextureVariations(me, c, wantD[c]));
        }
        if (!outfitDebounce_.Update(nowMs, true, policy::OutfitPolicy::Hash(liveD, liveT),
                                    policy::OutfitPolicy::Hash(wantD, wantT))) return;
        std::memcpy(localProfile_.compDraw, liveD, N);
        std::memcpy(localProfile_.compTex, liveT, N);
        CharProfilePayload out = localProfile_;
        out.playerId = 0;
        net.SendReliable(MsgType::CharProfileSave, out);
        GCIV_LOG("CharStudio: worn outfit changed outside the studio, saved to the server");
    }

    void ApplyLiveToLocal() {
        int32_t ep = IVHooks::Instance().GetCurrentEpisodeMemory();
        uint32_t targetModel = ModelHashForProfile(localProfile_, ep);
        iv::Ped me = iv::GetLocalPlayerPed();
        if (iv::DoesCharExist(me)) {
            uint32_t curModel = 0;
            iv::GetCharModel(me, &curModel);
            if (curModel == targetModel) {
                ApplyProfileToPed(me, localProfile_);
                return;
            }
        }
        QueueLocalModelChange(targetModel, true);
    }

    bool ApplyWardrobe(iv::Ped ped) const {
        if (!iv::DoesCharExist(ped)) return false;
        uint32_t model = 0;
        iv::GetCharModel(ped, &model);
        if (model != iv::Models::PLAYER_NIKO) return false;
        bool any = false;
        for (uint32_t i = 0; i < policy::WardrobeCodec::kCompCount; ++i) {
            const uint32_t d = hostWardrobe_.draw[i], t = hostWardrobe_.tex[i];
            const auto draws = iv::GetNumberOfCharDrawableVariations(ped, i);
            if (d >= draws) continue;
            const auto textures = iv::GetNumberOfCharTextureVariations(ped, i, d);
            if (!policy::RemoteProtagonistPolicy::ValidVariation(d, t, draws, textures)) continue;
            if (iv::GetCharDrawableVariation(ped, i) != d || iv::GetCharTextureVariation(ped, i) != t)
                iv::SetCharComponentVariation(ped, i, d, t);
            any = true;
        }
        return any;
    }

    void PollHostWardrobe(uint32_t nowMs, NetClient& net) {
        if (!needsHostWardrobeBroadcast_ && lastHostWardrobePollMs_ &&
            nowMs - lastHostWardrobePollMs_ < 1500u) return;
        lastHostWardrobePollMs_ = nowMs;
        const bool force = needsHostWardrobeBroadcast_;
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (iv::IsCharDead(me)) return;
        uint32_t model = 0;
        iv::GetCharModel(me, &model);
        if (model != iv::Models::PLAYER_NIKO) return;
        policy::HostWardrobe next;
        next.episode = IVHooks::Instance().GetCurrentEpisodeMemory();
        for (uint32_t c = 0; c < policy::WardrobeCodec::kCompCount; ++c) {
            next.draw[c] = static_cast<uint8_t>(iv::GetCharDrawableVariation(me, c));
            next.tex[c] = static_cast<uint8_t>(iv::GetCharTextureVariation(me, c));
        }
        needsHostWardrobeBroadcast_ = false;
        if (!force && next.episode == hostWardrobe_.episode && nowMs - lastWardrobeSendMs_ < 15000u &&
            !std::memcmp(next.draw, hostWardrobe_.draw, sizeof(next.draw)) &&
            !std::memcmp(next.tex, hostWardrobe_.tex, sizeof(next.tex))) return;
        hostWardrobe_ = next;
        lastWardrobeSendMs_ = nowMs;
        char hex[policy::WardrobeCodec::kHexLen + 1]{};
        policy::WardrobeCodec::EncodeHex(next.draw, next.tex, hex);
        CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:HWRD:%s:%c", hex, '0' + next.episode);
        net.SendReliable(MsgType::CoopCmd, cmd);
    }

    void Notify(const std::string& msg) {
        if (toastFn_) toastFn_(msg);
    }

    ToastFn toastFn_;
    CharProfilePayload localProfile_{};
    policy::HostWardrobe hostWardrobe_{};
    bool     lastKnownIsHost_            = false;
    bool     cutsceneLocked_             = false;
    bool     needsProfileBroadcast_      = false;
    bool     needsHostWardrobeBroadcast_ = false;
    uint32_t lastWardrobeSendMs_         = 0;
    uint32_t lastHostWardrobePollMs_     = 0;
    uint32_t pendingModelHash_           = 0;
    bool     pendingApplyVariations_     = false;
    uint32_t modelRequestMs_             = 0;
    uint32_t modelRetryAfterMs_          = 0;
    uint32_t lastHostAuditMs_            = 0;
    uint32_t lastPartnerAuditMs_         = 0;
    uint32_t lastDisturbanceMs_          = 0;
    uint32_t lastOutfitPollMs_           = 0;
    iv::Ped  watchedPed_                 = 0;
    bool     reapply_                    = false;
    policy::ChangeDebouncer outfitDebounce_;

    std::unordered_map<uint32_t, CharProfilePayload> remoteProfiles_;
    std::unordered_map<uint32_t, uint32_t>           remoteProfileVersions_;
};

} // namespace gciv
