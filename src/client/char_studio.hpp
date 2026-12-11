#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "../shared/protocol.hpp"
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
        remoteProfiles_.clear();
        remoteProfileVersions_.clear();
        pendingModelHash_ = 0;
        pendingApplyVariations_ = false;
        cutsceneLocked_ = false;
    }

    // Automatically enforces Story Protagonist on Partner -> Host and restores custom MP on Host -> Partner
    void OnRoleChanged(bool nowHost) {
        if (nowHost == lastKnownIsHost_) return;
        lastKnownIsHost_ = nowHost;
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

    void OnProfileData(const CharProfilePayload& payload, uint32_t localPlayerId, bool isHost) {
        if (payload.playerId == 0 || payload.playerId == localPlayerId) {
            localProfile_ = payload;
            localProfile_.playerId = 0;
            if (!isHost && localProfile_.enabled) {
                int32_t ep = IVHooks::Instance().GetCurrentEpisodeMemory();
                QueueLocalModelChange(ModelHashForProfile(localProfile_, ep), true);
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
    void Tick(uint32_t nowMs, bool isConnected, bool isHost, bool cutsceneActive = false) {
        if (cutsceneLocked_) return;
        if (isConnected) {
            OnRoleChanged(isHost);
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

        if (pendingModelHash_ == 0) return;

        // Avoid swapping player model while inside a vehicle, dead or in a cutscene
        iv::Ped me = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(me) || iv::IsCharDead(me)) return;
        if (iv::IsCharInAnyCar(me)) return;
        if (cutsceneActive) return;

        if (!iv::IsModelInCdimage(pendingModelHash_)) {
            GCIV_LOG("CharStudio: Model 0x%08X not in CD image", pendingModelHash_);
            pendingModelHash_ = 0;
            return;
        }

        if (!iv::HasModelLoaded(pendingModelHash_)) {
            if (nowMs >= modelRequestMs_ && (nowMs - modelRequestMs_ > 5000)) {
                GCIV_LOG("CharStudio: Model 0x%08X load timed out", pendingModelHash_);
                iv::MarkModelAsNoLongerNeeded(pendingModelHash_);
                pendingModelHash_ = 0;
                return;
            }
            iv::RequestModel(pendingModelHash_);
            return;
        }

        uint32_t curModel = 0;
        iv::GetCharModel(me, &curModel);
        if (curModel != pendingModelHash_) {
            // Preserve current weapon & armor across model swap
            uint32_t curWeapon = 0;
            uint32_t curArmour = 0;
            iv::GetCurrentCharWeapon(me, &curWeapon);
            iv::GetCharArmour(me, &curArmour);

            iv::ChangePlayerModel(iv::GetPlayerId(), pendingModelHash_);
            me = iv::GetLocalPlayerPed();
            if (iv::DoesCharExist(me)) {
                if (curArmour > 0) iv::AddArmourToChar(me, curArmour);
                if (policy::IsValidGiveableWeapon(curWeapon)) {
                    iv::GiveWeaponToChar(me, curWeapon, 120, false);
                    iv::SetCurrentCharWeapon(me, curWeapon, true);
                }
            }
        }

        if (pendingApplyVariations_ && iv::DoesCharExist(me)) {
            ApplyProfileToPed(me, localProfile_);
        }

        iv::MarkModelAsNoLongerNeeded(pendingModelHash_);
        pendingModelHash_ = 0;
        pendingApplyVariations_ = false;
    }

    const CharProfilePayload& GetLocalProfile() const { return localProfile_; }

private:
    void QueueLocalModelChange(uint32_t modelHash, bool applyVariations) {
        if (modelHash == 0) return;
        pendingModelHash_       = modelHash;
        pendingApplyVariations_ = applyVariations;
        modelRequestMs_         = GetTickCount();
        iv::RequestModel(modelHash);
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

    void Notify(const std::string& msg) {
        if (toastFn_) toastFn_(msg);
    }

    ToastFn toastFn_;
    CharProfilePayload localProfile_{};
    bool     lastKnownIsHost_        = false;
    bool     cutsceneLocked_         = false;
    uint32_t pendingModelHash_       = 0;
    bool     pendingApplyVariations_ = false;
    uint32_t modelRequestMs_         = 0;
    uint32_t lastHostAuditMs_        = 0;

    std::unordered_map<uint32_t, CharProfilePayload> remoteProfiles_;
    std::unordered_map<uint32_t, uint32_t>           remoteProfileVersions_;
};

} // namespace gciv
