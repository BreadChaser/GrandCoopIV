#pragma once

// Cutscene sync subsystem, split out of world_sync.hpp so both stay reviewable.
// The Host detects story cutscenes and relays CutsceneEvent packets; the Partner
// runs a crash-free 8-stage playback state machine. This header depends on no
// other client game header (no circular include with world_sync.hpp): every
// cross-subsystem action is injected through the small callbacks in Configure().

#include "char_studio.hpp"
#include "config.hpp"
#include "deep_telemetry.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "script_env_sync.hpp"
#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>

namespace gciv {

// Result of probing the Host's live PlayerState flags, used to recover from a
// lost CutsceneEvent(STOP) without ever leaving the Partner stuck on standby.
enum class HostCutsceneProbeState {
    Unknown,
    InCutscene,
    NotInCutscene,
};

class CutsceneSyncController {
public:
    using AllocVehNetIdFn     = std::function<uint32_t(iv::Vehicle)>;
    using BeginRegroupFn      = std::function<void(float, float, float, uint32_t, int8_t, uint32_t)>;
    using NotifyFn            = std::function<void(const std::string&)>;
    using CancelFadeRegroupFn = std::function<void()>;
    using HostCutsceneProbeFn = std::function<HostCutsceneProbeState()>;

    void Configure(AllocVehNetIdFn allocVehNetId, BeginRegroupFn beginRegroup, NotifyFn notify,
                   CancelFadeRegroupFn cancelFadeRegroup, HostCutsceneProbeFn hostProbe) {
        allocVehNetId_     = std::move(allocVehNetId);
        beginRegroup_      = std::move(beginRegroup);
        notify_            = std::move(notify);
        cancelFadeRegroup_ = std::move(cancelFadeRegroup);
        hostProbe_         = std::move(hostProbe);
    }

    // --- State used by WorldSync / HUD ---
    bool HostActive() const { return hostCutsceneActive_; }
    bool PartnerIn()  const { return partnerInCutscene_; }
    bool AnyActive()  const { return hostCutsceneActive_ || partnerInCutscene_; }
    int  PartnerStage() const { return partnerCutsceneStage_; }

    const std::string& HostName() const { return hostCutsceneName_; }

    const std::string& GetActiveCutsceneName() const {
        if (hostCutsceneActive_ && !hostCutsceneName_.empty()) return hostCutsceneName_;
        return partnerCutsceneName_;
    }

    bool IsPartnerInCutscene() const { return partnerInCutscene_; }

    bool IsCutsceneActive() const {
        return hostCutsceneActive_ || partnerInCutscene_ ||
               (iv::HasCutsceneLoaded() && !iv::HasCutsceneFinished());
    }

    bool IsPartnerWaitingToSkipCutscene() const {
        return partnerInCutscene_ && partnerCutsceneHostEnded_ &&
               (partnerCutsceneStage_ == 3 || partnerCutsceneStage_ == 4);
    }

    bool IsPartnerWaitingForHostCutscene() const {
        return partnerInCutscene_ && !partnerCutsceneHostEnded_ &&
               partnerCutsceneStage_ == 5;
    }

    // Clear all cutscene state (called from WorldSync::ResetAll).
    void Reset() {
        if (partnerInCutscene_ || partnerCutsceneStage_ != 0) {
            if (partnerCutsceneStage_ == 3 || partnerCutsceneStage_ == 4) {
                if (iv::HasCutsceneFinished()) {
                    iv::ClearCutscene();
                }
            }
            if (partnerCutsceneStreamingStoryModel_ != 0) {
                iv::MarkModelAsNoLongerNeeded(partnerCutsceneStreamingStoryModel_);
                partnerCutsceneStreamingStoryModel_ = 0;
            }
            iv::SetPlayerInvincible(iv::GetPlayerId(), false);
            partnerInCutscene_ = false;
            partnerCutsceneStage_ = 0;
            partnerCutsceneSwappedModel_ = false;
            partnerCutsceneName_.clear();
        }
        hostCutsceneEndPendingMs_ = 0;
        hostCutsceneActive_ = false;
        hostCutsceneName_.clear();
        pendingRegroupAfterCutscene_ = PendingCutsceneRegroup{};
        queuedCutscenePending_ = false;
        queuedCutsceneName_.clear();
        partnerHostNotInCutSinceMs_ = 0;
        partnerCutsceneFinishPendingMs_ = 0;
    }

    // --- Host: detect story cutscenes and relay CutsceneEvent packets ---
    void TickHostMonitor(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
        std::string curName = IVHooks::Instance().GetCurrentCutsceneName();
        bool loaded = iv::HasCutsceneLoaded();
        bool finished = iv::HasCutsceneFinished();
        bool activeNow = !curName.empty() && loaded && !finished;

        if (activeNow) {
            hostCutsceneEndPendingMs_ = 0;
            auto FillCutsceneCamOrPedPos = [&](CutsceneEventPayload& ce) {
                float cx = 0, cy = 0, cz = 0;
                uint32_t cam = 0;
                iv::GetRootCam(&cam);
                if (cam != 0) {
                    iv::GetCamPos(cam, &cx, &cy, &cz);
                }
                if (std::fabs(cx) > 0.5f || std::fabs(cy) > 0.5f || std::fabs(cz) > 0.5f) {
                    ce.posX = cx; ce.posY = cy; ce.posZ = cz;
                } else {
                    iv::GetCharCoordinates(localPed, &ce.posX, &ce.posY, &ce.posZ);
                }
            };
            if (!hostCutsceneActive_) {
                hostCutsceneActive_ = true;
                hostCutsceneName_   = curName;
                ScriptEnvSync::Instance().ReplayToPartners(net, 0);
                CutsceneEventPayload ce{};
                ce.active = 1;
                std::strncpy(ce.cutsceneName, curName.c_str(), sizeof(ce.cutsceneName) - 1);
                FillCutsceneCamOrPedPos(ce);
                net.SendReliable(MsgType::CutsceneEvent, ce);
                GCIV_LOG("WorldSync: Host cutscene started '%s' at cam=(%.1f,%.1f,%.1f)",
                         curName.c_str(), ce.posX, ce.posY, ce.posZ);
                uint32_t camIntr = 0;
                iv::GetInteriorAtCoords(ce.posX, ce.posY, ce.posZ, &camIntr);
                telem::EmitEvent(net, ce.posX, ce.posY, ce.posZ, "CUT_START %s in=%u", curName.c_str(), camIntr);
            } else if (curName != hostCutsceneName_) {
                // Transitioned directly to a new cutscene name
                hostCutsceneName_ = curName;
                CutsceneEventPayload ce{};
                ce.active = 1;
                std::strncpy(ce.cutsceneName, curName.c_str(), sizeof(ce.cutsceneName) - 1);
                FillCutsceneCamOrPedPos(ce);
                net.SendReliable(MsgType::CutsceneEvent, ce);
                GCIV_LOG("WorldSync: Host cutscene switched to '%s' at cam=(%.1f,%.1f,%.1f)",
                         curName.c_str(), ce.posX, ce.posY, ce.posZ);
            }
        } else if (hostCutsceneActive_) {
            // Debounce 1500ms: multi-part GTA IV cutscenes briefly report finished between scenes
            if (hostCutsceneEndPendingMs_ == 0) {
                hostCutsceneEndPendingMs_ = nowMs;
                return;
            }
            if (nowMs - hostCutsceneEndPendingMs_ < 1500) {
                return;
            }
            hostCutsceneEndPendingMs_ = 0;
            hostCutsceneActive_ = false;
            CutsceneEventPayload ce{};
            ce.active        = 0;
            ce.freeSeatIndex = -2;
            std::strncpy(ce.cutsceneName, hostCutsceneName_.c_str(), sizeof(ce.cutsceneName) - 1);
            iv::GetCharCoordinates(localPed, &ce.posX, &ce.posY, &ce.posZ);

            if (iv::IsCharInAnyCar(localPed)) {
                iv::Vehicle v = 0;
                iv::StoreCarCharIsInNoSave(localPed, &v);
                if (iv::DoesVehicleExist(v)) {
                    ce.hostInVehicle = 1;
                    ce.hostVehNetId  = allocVehNetId_ ? allocVehNetId_(v) : 0;
                    uint32_t maxP = 0;
                    iv::GetMaximumNumberOfPassengers(v, &maxP);
                    for (uint32_t s = 0; s < std::min<uint32_t>(maxP, 8); ++s) {
                        if (iv::IsCarPassengerSeatFree(v, s)) {
                            ce.freeSeatIndex = static_cast<int8_t>(s);
                            break;
                        }
                    }
                }
            }
            net.SendReliable(MsgType::CutsceneEvent, ce);
            GCIV_LOG("WorldSync: Host cutscene ended '%s'", hostCutsceneName_.c_str());
            hostCutsceneName_.clear();
        }
    }

    // --- Partner: incoming CutsceneEvent (start / stop / switch / queue) ---
    void OnEvent(const CutsceneEventPayload& ce, const ClientConfig& cfg,
                 CharStudio& studio, uint32_t nowMs) {
        // Sanitize wire coords once: bad camera/regroup coords crash GTA IV
        // natives, but a cutscene must still run without them.
        float ceX = ce.posX, ceY = ce.posY, ceZ = ce.posZ;
        if (!policy::WireSanitizer::IsValidWorldPos(ceX, ceY, ceZ)) {
            ceX = 0.0f; ceY = 0.0f; ceZ = 0.0f;
            GCIV_LOG("WorldSync: Zeroed invalid cutscene coords from wire");
        }
        if (ce.active != 0) {
            if (!cfg.cutsceneSync) return;
            char nameBuf[49] = {};
            std::memcpy(nameBuf, ce.cutsceneName, 48);
            if (!policy::CutsceneNamePolicy::IsValidCutsceneName(nameBuf)) {
                GCIV_LOG("WorldSync: Dropped invalid/non-printable cutscene name from wire");
                return;
            }
            std::string reqName(nameBuf);

            // Ignore duplicate start for the exact cutscene already loading/playing
            if (partnerInCutscene_ && partnerCutsceneName_ == reqName &&
                partnerCutsceneStage_ >= 1 && partnerCutsceneStage_ <= 5) {
                GCIV_LOG("WorldSync: Ignoring duplicate start for cutscene '%s'", nameBuf);
                return;
            }

            if (cancelFadeRegroup_) cancelFadeRegroup_();
            pendingRegroupAfterCutscene_.active = false;

            // If another cutscene is currently loading/playing, NEVER call StopCutscene (0x50FF1428 crashes!)
            // or ClearCutscene + ChangePlayerModel on the same frame! Advance state BEFORE clearing.
            if (partnerCutsceneStage_ == 3 || partnerCutsceneStage_ == 4) {
                queuedCutscenePending_  = true;
                queuedCutsceneName_     = reqName;
                queuedCutsceneX_        = ceX;
                queuedCutsceneY_        = ceY;
                queuedCutsceneZ_        = ceZ;
                partnerCutsceneReadyMs_ = nowMs + 100;
                partnerCutsceneStage_   = 6;
                GCIV_LOG("WorldSync: Switching cutscene -> safely clearing '%s' before '%s'",
                         partnerCutsceneName_.c_str(), nameBuf);
                return;
            }
            if (partnerCutsceneStage_ == 6 || partnerCutsceneStage_ == 7 || partnerCutsceneStage_ == 8) {
                queuedCutscenePending_ = true;
                queuedCutsceneName_    = reqName;
                queuedCutsceneX_       = ceX;
                queuedCutsceneY_       = ceY;
                queuedCutsceneZ_       = ceZ;
                GCIV_LOG("WorldSync: Queued next cutscene '%s' while previous teardown finishes", nameBuf);
                return;
            }

            StartSequence(reqName, ceX, ceY, ceZ, studio, nowMs);
        } else {
            // ALWAYS record that Host ended the cutscene (fixes Stage 6 race condition where STOP
            // arriving during Stage 6's 250ms settle left partnerCutsceneHostEnded_==false and
            // trapped Partner forever in Stage 5 black-screen standby!).
            partnerCutsceneHostEnded_ = true;
            queuedCutscenePending_ = false;
            queuedCutsceneName_.clear();

            if (cfg.autoFollowHost) {
                pendingRegroupAfterCutscene_.active    = true;
                pendingRegroupAfterCutscene_.x         = ceX;
                pendingRegroupAfterCutscene_.y         = ceY;
                pendingRegroupAfterCutscene_.z         = ceZ;
                pendingRegroupAfterCutscene_.vehNetId  = (ce.hostInVehicle != 0) ? ce.hostVehNetId : 0;
                pendingRegroupAfterCutscene_.seatIndex = ce.freeSeatIndex;
            } else {
                pendingRegroupAfterCutscene_.active = false;
            }

            if (partnerCutsceneStage_ == 3 || partnerCutsceneStage_ == 4) {
                // NEVER call ClearCutscene/ClearNamedCutscene while !HasCutsceneFinished() — GTA IV hangs!
                // Wait until HasCutsceneFinished() becomes true (Partner presses Backspace/Space or it ends naturally).
                partnerCutsceneHostEnded_ = true;
                if (partnerCutsceneStage_ == 4 && iv::HasCutsceneFinished()) {
                    partnerCutsceneReadyMs_ = nowMs + 250;
                    partnerCutsceneStage_   = 6;
                }
                GCIV_LOG("WorldSync: Host ended/skipped cutscene '%s' -> waiting for native finish/Backspace skip (no force-clear)",
                         partnerCutsceneName_.c_str());
            } else if (partnerCutsceneStage_ == 1 || partnerCutsceneStage_ == 2 || partnerCutsceneStage_ == 5) {
                if (partnerCutsceneStreamingStoryModel_ != 0) {
                    iv::MarkModelAsNoLongerNeeded(partnerCutsceneStreamingStoryModel_);
                    partnerCutsceneStreamingStoryModel_ = 0;
                }
                partnerCutsceneReadyMs_ = nowMs + 350;
                partnerCutsceneStage_   = 7;
                GCIV_LOG("WorldSync: Host ended cutscene '%s' -> staged restore",
                         partnerCutsceneName_.c_str());
            } else if (partnerCutsceneStage_ == 0) {
                if (pendingRegroupAfterCutscene_.active) {
                    pendingRegroupAfterCutscene_.active = false;
                    if (beginRegroup_) {
                        beginRegroup_(pendingRegroupAfterCutscene_.x, pendingRegroupAfterCutscene_.y,
                                      pendingRegroupAfterCutscene_.z, pendingRegroupAfterCutscene_.vehNetId,
                                      pendingRegroupAfterCutscene_.seatIndex, nowMs);
                    }
                }
            }
        }
    }

    // --- Partner: advance the 8-stage playback state machine ---
    void TickPartner(uint32_t nowMs, iv::Ped localPed, NetClient& net, CharStudio& studio) {
        iv::Player pid = iv::GetPlayerId();
        uint32_t storyModel = iv::Models::StoryProtagonistForEpisode(
            IVHooks::Instance().GetCurrentEpisodeMemory());

        // Live fallback from Host's 20Hz PlayerState: if CutsceneEvent(STOP) was ever lost or
        // arrived out of order, detect that Host is no longer in a cutscene after 2.5s so Partner
        // can NEVER get stuck forever on a black standby screen!
        if (!partnerCutsceneHostEnded_ && (nowMs - partnerCutsceneStartMs_) >= 3000u) {
            const bool hostGone =
                hostProbe_ && hostProbe_() == HostCutsceneProbeState::NotInCutscene;
            if (hostGone) {
                if (partnerHostNotInCutSinceMs_ == 0) {
                    partnerHostNotInCutSinceMs_ = nowMs;
                } else if (policy::CutsceneStagePolicy::ShouldFallbackUnlockFromHostFlag(
                               partnerHostNotInCutSinceMs_, nowMs)) {
                    partnerCutsceneHostEnded_ = true;
                    GCIV_LOG("WorldSync: Detected Host exited cutscene via PlayerState fallback -> unlocking Partner");
                }
            } else {
                partnerHostNotInCutSinceMs_ = 0;
            }
        } else {
            partnerHostNotInCutSinceMs_ = 0;
        }

        if (partnerCutsceneStage_ == 1) {
            if (policy::CutsceneStagePolicy::ShouldAbortPreloadStage(
                    1, partnerCutsceneHostEnded_, queuedCutscenePending_)) {
                partnerCutsceneReadyMs_ = nowMs + 100;
                partnerCutsceneStage_ = 7;
                return;
            }
            uint32_t curModel = 0;
            if (iv::DoesCharExist(localPed)) {
                iv::GetCharModel(localPed, &curModel);
            }
            if (curModel != storyModel) {
                if (partnerCutsceneStreamingStoryModel_ != storyModel) {
                    partnerCutsceneStreamingStoryModel_ = storyModel;
                    iv::RequestModel(storyModel);
                }
                if (!iv::HasModelLoaded(storyModel)) {
                    if (nowMs - partnerCutsceneStartMs_ >= 5000) {
                        GCIV_LOG("WorldSync: Story model load timed out before cutscene '%s' -> staying in standby",
                                 partnerCutsceneName_.c_str());
                        iv::MarkModelAsNoLongerNeeded(storyModel);
                        partnerCutsceneStreamingStoryModel_ = 0;
                        partnerCutsceneStage_ = 5;
                    }
                    return;
                }
                PedWeaponSnapshot wepSnap{};
                uint32_t curArmour = 0;
                if (iv::DoesCharExist(localPed)) {
                    SnapshotPedWeapons(localPed, wepSnap);
                    iv::GetCharArmour(localPed, &curArmour);
                }
                iv::ChangePlayerModel(pid, storyModel);
                iv::MarkModelAsNoLongerNeeded(storyModel);
                partnerCutsceneStreamingStoryModel_ = 0;
                partnerCutsceneSwappedModel_ = true;
                iv::Ped postSwapPed = iv::GetLocalPlayerPed();
                if (iv::DoesCharExist(postSwapPed)) {
                    if (curArmour > 0) iv::AddArmourToChar(postSwapPed, curArmour);
                    RestorePedWeapons(postSwapPed, wepSnap);
                }
                // Apply Host's synced Story Protagonist outfit immediately so cutscene Niko
                // wears Host's actual clothes rather than default model-swap clothes.
                studio.ApplyHostWardrobeToLocalPed();
                // Wait 300ms so GTA IV finishes rebuilding CPlayerPed wardrobe buffers before InitCutscene
                partnerCutsceneReadyMs_ = nowMs + 300;
                partnerCutsceneStage_ = 2;
                return;
            }
            studio.ApplyHostWardrobeToLocalPed();
            partnerCutsceneReadyMs_ = nowMs + 100;
            partnerCutsceneStage_ = 2;
            return;
        }

        if (partnerCutsceneStage_ == 2) {
            if (policy::CutsceneStagePolicy::ShouldAbortPreloadStage(
                    2, partnerCutsceneHostEnded_, queuedCutscenePending_)) {
                partnerCutsceneReadyMs_ = nowMs + 100;
                partnerCutsceneStage_ = 7;
                return;
            }
            if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0) return;
            // Re-apply Host's protagonist outfit after the 300ms wardrobe settle window right
            // before InitCutscene so GTA IV's cutscene actor clones Host's exact clothing.
            studio.ApplyHostWardrobeToLocalPed();
            // Pre-load cutscene room/interior + map geometry ONCE BEFORE InitCutscene (before audio starts!)
            float ex = 0, ey = 0, ez = 0;
            if (ScriptEnvSync::Instance().GetPartnerExtraRoom(ex, ey, ez)) {
                StreamCutsceneSceneAt(ex, ey, ez, true, true);
            } else {
                StreamCutsceneSceneAt(partnerCutsceneX_, partnerCutsceneY_, partnerCutsceneZ_, true, false);
            }
            iv::MakePlayerSafeForCutscene(pid);
            iv::InitCutscene(partnerCutsceneName_.c_str());
            partnerCutsceneStartMs_ = nowMs;
            partnerCutsceneStage_ = 3;
            GCIV_LOG("WorldSync: InitCutscene('%s') called on Partner (scene+interior preloaded)",
                     partnerCutsceneName_.c_str());
            return;
        }

        if (partnerCutsceneStage_ == 3) {
            if (partnerCutsceneHostEnded_) {
                // Host already finished/skipped before our cutscene even started playing!
                GCIV_LOG("WorldSync: Host ended cutscene '%s' during load -> skipping playback cleanly",
                         partnerCutsceneName_.c_str());
                partnerCutsceneReadyMs_ = nowMs + 100;
                partnerCutsceneStage_ = 6;
                return;
            }
            if (iv::HasCutsceneLoaded()) {
                // Start cutscene cleanly with ZERO blocking LoadScene/LoadAllObjectsNow after StartCutscene()
                // so video and audio stay 100% in sync from frame 0!
                iv::StartCutscene();
                iv::DoScreenFadeIn(350);
                partnerCutsceneStartMs_ = nowMs;
                partnerLastCutCamCheckMs_ = nowMs;
                partnerCutsceneStage_ = 4;
                GCIV_LOG("WorldSync: Partner cutscene '%s' PLAYING!", partnerCutsceneName_.c_str());
                telem::EmitEvent(net, partnerCutsceneX_, partnerCutsceneY_, partnerCutsceneZ_,
                                 "CUT_PLAY %s", partnerCutsceneName_.c_str());
            } else if (nowMs - partnerCutsceneStartMs_ >= 7000) {
                GCIV_LOG("WorldSync: Partner cutscene '%s' load timed out (7s) -> staged cleanup",
                         partnerCutsceneName_.c_str());
                telem::EmitEvent(net, partnerCutsceneX_, partnerCutsceneY_, partnerCutsceneZ_,
                                 "CUT_LOAD_TO %s", partnerCutsceneName_.c_str());
                partnerCutsceneReadyMs_ = nowMs + 100;
                partnerCutsceneStage_ = 6;
            }
            return;
        }

        if (partnerCutsceneStage_ == 4) {
            // Do NOT call LoadScene/StartLoadScene/LoadAllObjectsNow during active cutscene playback:
            // blocking streaming stalls the video thread while cutscene audio runs ahead!
            // Only activate an interior if the cutscene camera enters a new interior room.
            if (nowMs - partnerLastCutCamCheckMs_ >= 1000) {
                partnerLastCutCamCheckMs_ = nowMs;
                uint32_t cam = 0;
                iv::GetRootCam(&cam);
                if (cam != 0) {
                    float cx = 0, cy = 0, cz = 0;
                    iv::GetCamPos(cam, &cx, &cy, &cz);
                    uint32_t intr = 0;
                    iv::GetInteriorAtCoords(cx, cy, cz, &intr);
                    if (intr != 0) {
                        iv::ActivateInterior(intr, true);
                    }
                }
            }
            if ((nowMs - partnerCutsceneStartMs_) >= 800 && iv::HasCutsceneFinished()) {
                // Debounce 900ms while Host is still watching so multi-section cutscenes like 'intro'
                // (which briefly report HasCutsceneFinished between sections) don't kick Partner out early!
                if (partnerCutsceneHostEnded_) {
                    partnerCutsceneFinishPendingMs_ = 0;
                    partnerCutsceneReadyMs_ = nowMs + 250;
                    partnerCutsceneStage_ = 6;
                    GCIV_LOG("WorldSync: Partner cutscene '%s' skipped after Host ended -> staged clear",
                             partnerCutsceneName_.c_str());
                } else {
                    if (partnerCutsceneFinishPendingMs_ == 0) {
                        partnerCutsceneFinishPendingMs_ = nowMs;
                    } else if (nowMs - partnerCutsceneFinishPendingMs_ >= 900) {
                        partnerCutsceneFinishPendingMs_ = 0;
                        partnerCutsceneReadyMs_ = nowMs + 250;
                        partnerCutsceneStage_ = 6;
                        GCIV_LOG("WorldSync: Partner cutscene '%s' finished/skipped natively -> staged clear",
                                 partnerCutsceneName_.c_str());
                    }
                }
            } else {
                partnerCutsceneFinishPendingMs_ = 0;
            }
            return;
        }

        // Stage 6: Only called AFTER HasCutsceneFinished() is true (never mid-playback!).
        // Advance stage FIRST so nothing can ever loop; call ClearCutscene() cleanly.
        if (partnerCutsceneStage_ == 6) {
            if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0) return;
            const int nextStage = policy::CutsceneStagePolicy::NextStageAfterClear(
                partnerCutsceneHostEnded_, queuedCutscenePending_);
            const bool waitHost = (nextStage == 5);
            partnerCutsceneStage_ = nextStage;
            partnerCutsceneReadyMs_ = nowMs + 500;
            iv::ClearCutscene();
            if (waitHost) {
                iv::DoScreenFadeOut(250);
                iv::SetPlayerControl(pid, false);
                GCIV_LOG("WorldSync: Partner skipped early -> holding in standby until Host finishes cutscene");
                return;
            }
            GCIV_LOG("WorldSync: ClearCutscene() completed cleanly -> 500ms settle before MP restore");
            return;
        }

        // Stage 5: Standby while waiting for Host to finish cutscene (keeps Partner locked & synced)
        if (partnerCutsceneStage_ == 5) {
            iv::SetPlayerControl(pid, false);
            if (partnerCutsceneHostEnded_ || queuedCutscenePending_) {
                partnerCutsceneReadyMs_ = nowMs + 250;
                partnerCutsceneStage_ = 7;
            }
            return;
        }

        // Stage 7: 500ms after ClearCutscene(), either start queued cutscene or safely restore MP character
        if (partnerCutsceneStage_ == 7) {
            if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0) return;
            if (queuedCutscenePending_) {
                queuedCutscenePending_ = false;
                std::string nextName = queuedCutsceneName_;
                queuedCutsceneName_.clear();
                StartSequence(nextName, queuedCutsceneX_, queuedCutsceneY_, queuedCutsceneZ_,
                              studio, nowMs);
                return;
            }
            iv::SetPlayerInvincible(pid, false);
            iv::SetPlayerControl(pid, true);
            iv::DoScreenFadeIn(350);
            if (partnerCutsceneSwappedModel_) {
                partnerCutsceneSwappedModel_ = false;
                studio.RestoreLocalProfileAfterCutscene();
            } else {
                studio.SetCutsceneLock(false);
            }
            partnerCutsceneReadyMs_ = nowMs + 450;
            partnerCutsceneStage_ = 8;
            GCIV_LOG("WorldSync: Post-cutscene MP profile restore triggered -> 450ms settle before regroup");
            return;
        }

        // Stage 8: 450ms after ChangePlayerModel(), finish cleanup, re-enable controls, and run deferred regroup
        if (partnerCutsceneStage_ == 8) {
            if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0) return;
            partnerInCutscene_ = false;
            partnerCutsceneStage_ = 0;
            partnerCutsceneName_.clear();
            partnerCutsceneFinishPendingMs_ = 0;
            // ChangePlayerModel can clear IS_PLAYER_CONTROL_ON asynchronously — re-enable cleanly here!
            iv::SetPlayerControl(pid, true);
            iv::SetPlayerInvincible(pid, false);
            iv::DoScreenFadeIn(300);
            ScriptEnvSync::Instance().FlushDeferredPartnerIplRemovals();
            if (queuedCutscenePending_) {
                queuedCutscenePending_ = false;
                std::string nextName = queuedCutsceneName_;
                queuedCutsceneName_.clear();
                StartSequence(nextName, queuedCutsceneX_, queuedCutsceneY_, queuedCutsceneZ_,
                              studio, nowMs);
                return;
            }
            if (pendingRegroupAfterCutscene_.active) {
                PendingCutsceneRegroup rg = pendingRegroupAfterCutscene_;
                pendingRegroupAfterCutscene_.active = false;
                if (beginRegroup_) {
                    beginRegroup_(rg.x, rg.y, rg.z, rg.vehNetId, rg.seatIndex, nowMs);
                }
            }
            GCIV_LOG("WorldSync: Cutscene teardown & regroup complete");
            return;
        }
    }

private:
    struct PendingCutsceneRegroup {
        bool     active    = false;
        float    x = 0, y = 0, z = 0;
        uint32_t vehNetId  = 0;
        int8_t   seatIndex = -2;
    };

    void StreamCutsceneSceneAt(float x, float y, float z, bool blockingLoad,
                               bool isScriptExtraRoom = false) {
        if (std::fabs(x) < 0.5f && std::fabs(y) < 0.5f && std::fabs(z) < 0.5f) return;
        iv::RequestCollisionAtPosn(x, y, z);
        // Never overwrite an authoritative script SET_CUTSCENE_EXTRA_ROOM_POS with camera coords!
        if (isScriptExtraRoom || !ScriptEnvSync::Instance().HasPartnerExtraRoom()) {
            iv::SetCutsceneExtraRoomPos(x, y, z);
        }
        uint32_t intr = 0;
        iv::GetInteriorAtCoords(x, y, z, &intr);
        if (intr != 0) {
            iv::ActivateInterior(intr, true);
        }
        if (blockingLoad) {
            iv::LoadScene(x, y, z);
            iv::LoadAllObjectsNow();
        } else {
            iv::StartLoadScene(x, y, z);
        }
        partnerLastCutCamX_ = x;
        partnerLastCutCamY_ = y;
        partnerLastCutCamZ_ = z;
        partnerCutCamLoaded_ = true;
    }

    void StartSequence(const std::string& reqName, float x, float y, float z,
                       CharStudio& studio, uint32_t nowMs) {
        if (partnerCutsceneStreamingStoryModel_ != 0) {
            iv::MarkModelAsNoLongerNeeded(partnerCutsceneStreamingStoryModel_);
            partnerCutsceneStreamingStoryModel_ = 0;
        }
        partnerCutsceneName_    = reqName;
        partnerCutsceneX_       = x;
        partnerCutsceneY_       = y;
        partnerCutsceneZ_       = z;
        partnerCutsceneStartMs_ = nowMs;
        partnerCutsceneReadyMs_ = nowMs;
        partnerHostNotInCutSinceMs_ = 0;
        partnerCutsceneStage_   = 1;
        partnerCutsceneHostEnded_ = false;
        partnerCutCamLoaded_    = false;
        partnerLastCutCamCheckMs_ = 0;
        partnerLastCutCamX_ = partnerLastCutCamY_ = partnerLastCutCamZ_ = 0.0f;
        partnerInCutscene_      = true;
        studio.SetCutsceneLock(true);
        iv::SetPlayerInvincible(iv::GetPlayerId(), true);

        // Exit vehicle onto safe ground where Partner already stands — NEVER teleport Partner's ped
        // to cutscene camera coords (e.g. mid-air over the ocean on the Platypus ship!).
        iv::Ped me = iv::GetLocalPlayerPed();
        if (iv::DoesCharExist(me) && iv::IsCharInAnyCar(me)) {
            float mx = 0, my = 0, mz = 0;
            iv::GetCharCoordinates(me, &mx, &my, &mz);
            iv::WarpCharFromCarToCoord(me, mx, my, mz + 0.3f);
        }

        GCIV_LOG("WorldSync: Preparing synced cutscene '%s' at (%.1f,%.1f,%.1f)",
                 reqName.c_str(), x, y, z);
        if (notify_) notify_(std::string("Syncing cutscene: ") + reqName);
    }

    AllocVehNetIdFn     allocVehNetId_;
    BeginRegroupFn      beginRegroup_;
    NotifyFn            notify_;
    CancelFadeRegroupFn cancelFadeRegroup_;
    HostCutsceneProbeFn hostProbe_;

    bool        hostCutsceneActive_ = false;
    std::string hostCutsceneName_;
    uint32_t    hostCutsceneEndPendingMs_ = 0;

    bool        partnerInCutscene_ = false;
    int         partnerCutsceneStage_ = 0;
    uint32_t    partnerCutsceneStartMs_ = 0;
    uint32_t    partnerCutsceneReadyMs_ = 0;
    uint32_t    partnerCutsceneFinishPendingMs_ = 0;
    uint32_t    partnerHostNotInCutSinceMs_ = 0;
    uint32_t    partnerCutsceneStreamingStoryModel_ = 0;
    bool        partnerCutsceneSwappedModel_ = false;
    bool        partnerCutsceneHostEnded_ = false;
    float       partnerCutsceneX_ = 0, partnerCutsceneY_ = 0, partnerCutsceneZ_ = 0;
    std::string partnerCutsceneName_;
    bool        partnerCutCamLoaded_ = false;
    uint32_t    partnerLastCutCamCheckMs_ = 0;
    float       partnerLastCutCamX_ = 0, partnerLastCutCamY_ = 0, partnerLastCutCamZ_ = 0;

    bool        queuedCutscenePending_ = false;
    std::string queuedCutsceneName_;
    float       queuedCutsceneX_ = 0, queuedCutsceneY_ = 0, queuedCutsceneZ_ = 0;

    PendingCutsceneRegroup pendingRegroupAfterCutscene_{};
};

} // namespace gciv
