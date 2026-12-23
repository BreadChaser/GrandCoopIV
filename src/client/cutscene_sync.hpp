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
#include "scene_room.hpp"
#include "script_env_sync.hpp"
#include "../shared/protocol.hpp"
#include "../shared/cutscene_policy.hpp"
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

    bool RegroupHeld() const { return heldRegroup_.active; }
    bool HasPartnerWork() const {
        return partnerInCutscene_ || pendingRegroupAfterCutscene_.active || heldRegroup_.active;
    }

    const std::string& HostName() const { return hostCutsceneName_; }

    bool IsPartnerPlaybackActive() const { return partnerCutsceneStage_ == 4; }

    bool IsCutsceneActive() const {
        if (AnyActive()) return true;
        // Native scripts can set the cutscene name before starting playback.
        return policy::CutsceneStagePolicy::IsNativePlayback(iv::HasCutsceneLoaded(),
                                                            iv::HasCutsceneFinished());
    }

    bool IsPartnerWaitingToSkipCutscene() const {
        return IsPartnerPlaybackActive() &&
               (partnerCutsceneHostEnded_ || HasQueuedCutscene());
    }

    bool IsPartnerWaitingForHostCutscene() const {
        return partnerInCutscene_ && !partnerCutsceneHostEnded_ &&
               partnerCutsceneStage_ == 5;
    }

    void ScheduleRegroup(float x, float y, float z, uint32_t vehNetId, int8_t seatIndex) {
        pendingRegroupAfterCutscene_ = {true, x, y, z, vehNetId, seatIndex};
    }

    // Clear all cutscene state (called from WorldSync::ResetAll).
    void Reset() {
        if (partnerInCutscene_ || partnerCutsceneStage_ != 0) {
            if (partnerCutsceneStage_ == 3 || partnerCutsceneStage_ == 4 ||
                partnerCutsceneStage_ == 6) {
                if (iv::HasCutsceneFinished()) {
                    iv::ClearCutscene();
                }
            }
            ReleaseStoryModel();
            if (policy::CutscenePlayerPolicy::NeedsPlayerRestore(partnerCutsceneOwnsPlayer_,
                                                                 partnerControlSuppressed_)) {
                RestoreLocalPlayer(iv::GetPlayerId(), partnerCutsceneOwnsPlayer_);
            }
            partnerInCutscene_ = false;
            partnerCutsceneStage_ = 0;
            partnerCutsceneOwnsPlayer_ = false;
            partnerCutscenePlaybackStarted_ = false;
            partnerCutsceneSwappedModel_ = false;
            partnerCutsceneName_.clear();
        }
        OnDisconnected();
        partnerHostNotInCutSinceMs_ = 0;
        partnerCutsceneFinishPendingMs_ = 0;
    }

    void OnHostChanged(uint32_t seq) {
        ResetHostMonitor();
        // A new Host's start can arrive before RoleUpdate. In that case it is already
        // newer than the handoff and should continue to play.
        if (!eventOrder_.Accept(seq)) return;
        EndPartnerPlayback();
    }

    void OnDisconnected() {
        ResetHostMonitor();
        eventOrder_ = {};
        EndPartnerPlayback();
    }

    // --- Host: detect story cutscenes and relay CutsceneEvent packets ---
    void TickHostMonitor(uint32_t nowMs, iv::Ped localPed, NetClient& net) {
        std::string curName = IVHooks::Instance().GetCurrentCutsceneName();
        bool loaded = iv::HasCutsceneLoaded();
        bool finished = iv::HasCutsceneFinished();
        bool activeNow = !curName.empty() && loaded && !finished;
        if (curName.empty()) hostPreloadName_.clear();
        else if (!activeNow && !hostCutsceneActive_ && curName != hostPreloadName_) {
            SendPreload(net, curName, localPed);
        }

        if (activeNow) {
            hostCutsceneEndPendingMs_ = 0;
            room_.TickHost(nowMs, curName, net);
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
                ScriptEnvSync::Instance().BindHostExtraRoomToCutscene(curName);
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
                ScriptEnvSync::Instance().BindHostExtraRoomToCutscene(curName);
                CutsceneEventPayload ce{};
                ce.active = 1;
                std::strncpy(ce.cutsceneName, curName.c_str(), sizeof(ce.cutsceneName) - 1);
                FillCutsceneCamOrPedPos(ce);
                net.SendReliable(MsgType::CutsceneEvent, ce);
                GCIV_LOG("WorldSync: Host cutscene switched to '%s' at cam=(%.1f,%.1f,%.1f)",
                         curName.c_str(), ce.posX, ce.posY, ce.posZ);
            }
        } else if (hostCutsceneActive_) {
            // A different native name marks a new scene. Unnamed gaps can still
            // occur between sections of the same scene.
            const bool namedReplacement = !curName.empty() && curName != hostCutsceneName_;
            if (hostCutsceneEndPendingMs_ == 0) {
                hostCutsceneEndPendingMs_ = nowMs;
            }
            if (!policy::CutsceneStagePolicy::CanEndHostCutscene(
                    namedReplacement, hostCutsceneEndPendingMs_, nowMs)) {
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
            ScriptEnvSync::Instance().EndHostCutsceneExtraRoom(hostCutsceneName_);
            hostCutsceneName_.clear();
            if (namedReplacement) SendPreload(net, curName, localPed);
        }
    }

    bool OnRoom(const char* text) { return room_.OnMessage(text); }

    void OnPreload(const CoopCmdPayload& cmd, const ClientConfig& cfg, CharStudio& studio,
                   uint32_t nowMs, uint32_t seq) {
        if (!cfg.cutsceneSync || !policy::CutsceneStagePolicy::CanAcceptPreload(
                partnerInCutscene_, partnerCutsceneHostEnded_, partnerCutsceneStage_)) return;
        char name[sizeof(cmd.text) - 10u + 1u]{};
        std::memcpy(name, cmd.text + 10, sizeof(name) - 1u);
        if (!policy::CutsceneNamePolicy::IsValidCutsceneName(name) ||
            !policy::CutsceneRoomPolicy::HasSceneAnchor(cmd.x, cmd.y, cmd.z) ||
            !eventOrder_.Accept(seq)) return;
        if (cancelFadeRegroup_) cancelFadeRegroup_();
        pendingRegroupAfterCutscene_.active = false;
        heldRegroup_ = {};
        if (partnerInCutscene_) {
            QueueCutscene(name, cmd.x, cmd.y, cmd.z, false);
            return;
        }
        StartSequence(name, cmd.x, cmd.y, cmd.z, studio, nowMs, false);
    }

    // --- Partner: incoming CutsceneEvent (start / stop / switch / queue) ---
    void OnEvent(const CutsceneEventPayload& ce, const ClientConfig& cfg,
                 CharStudio& studio, uint32_t nowMs, uint32_t seq) {
        char nameBuf[sizeof(ce.cutsceneName) + 1] = {};
        std::memcpy(nameBuf, ce.cutsceneName, sizeof(ce.cutsceneName));
        if (ce.active != 0 && !policy::CutsceneNamePolicy::IsValidCutsceneName(nameBuf)) {
            GCIV_LOG("WorldSync: Dropped invalid/non-printable cutscene name from wire");
            return;
        }
        if (!eventOrder_.Accept(seq)) return;

        // Sanitize wire coords once: bad camera/regroup coords crash GTA IV
        // natives, but a cutscene must still run without them.
        float ceX = ce.posX, ceY = ce.posY, ceZ = ce.posZ;
        const bool validPosition = policy::WireSanitizer::IsValidWorldPos(ceX, ceY, ceZ);
        if (!validPosition) {
            ceX = 0.0f; ceY = 0.0f; ceZ = 0.0f;
            GCIV_LOG("WorldSync: Zeroed invalid cutscene coords from wire");
        }
        if (ce.active != 0) {
            if (!cfg.cutsceneSync) return;
            std::string reqName(nameBuf);

            if (HasQueuedCutscene() && queuedCutscene_.name == reqName) {
                queuedCutscene_.confirmed = true;
                CorrectPlace(ceX, ceY, ceZ, queuedCutscene_.x, queuedCutscene_.y, queuedCutscene_.z);
                return;
            }

            // Ignore duplicate start for the exact cutscene already loading/playing
            if (!partnerCutsceneHostEnded_ && !HasQueuedCutscene() &&
                partnerInCutscene_ && partnerCutsceneName_ == reqName &&
                partnerCutsceneStage_ >= 1 && partnerCutsceneStage_ <= 5) {
                if (!partnerStartConfirmed_) {
                    partnerStartConfirmed_ = true;
                    GCIV_LOG("WorldSync: Host confirmed start for cutscene '%s'", nameBuf);
                    if (CorrectPlace(ceX, ceY, ceZ, partnerCutsceneX_, partnerCutsceneY_, partnerCutsceneZ_) &&
                        partnerScene_.requested) BringToScene(ceX, ceY, ceZ); // else the request does it
                }
                return;
            }

            if (cancelFadeRegroup_) cancelFadeRegroup_();
            pendingRegroupAfterCutscene_.active = false;
            heldRegroup_ = {};

            // An initialized native cutscene owns the engine until teardown. A replacement
            // can queue here and let TickPartner finish the load/playback before clearing it.
            if (partnerScene_.pending ||
                policy::CutsceneStagePolicy::ShouldQueueReplacement(partnerCutsceneStage_, HasQueuedCutscene())) {
                QueueCutscene(reqName, ceX, ceY, ceZ, true);
                return;
            }

            autoFollow_ = cfg.autoFollowHost;
            StartSequence(reqName, ceX, ceY, ceZ, studio, nowMs);
        } else {
            // STOP is authoritative for the latest start, including when it is still queued.
            partnerCutsceneHostEnded_ = true;
            queuedCutscene_ = {};

            if (cfg.autoFollowHost && validPosition) {
                ScheduleRegroup(ceX, ceY, ceZ, ce.hostInVehicle ? ce.hostVehNetId : 0,
                                ce.freeSeatIndex);
            } else {
                pendingRegroupAfterCutscene_.active = false;
            }

        }
    }

    // --- Partner: advance the 8-stage playback state machine ---
    void TickPartner(uint32_t nowMs, iv::Ped localPed, NetClient& net, CharStudio& studio) {
        if (!partnerInCutscene_) {
            if (heldRegroup_.active && !policy::CutsceneRegroupPolicy::Hold(studio.WearsOwnBody(), nowMs - heldSinceMs_)) {
                pendingRegroupAfterCutscene_ = heldRegroup_;
                heldRegroup_ = {};
            }
            if (!IsNativeCutsceneBusy() && iv::IsScreenFadedIn()) BeginPendingRegroup(nowMs);
            return;
        }

        const iv::Player pid = iv::GetPlayerId();

#ifdef GCIV_DEV_TELEMETRY
        if (partnerCutsceneStage_ >= 1 && partnerCutsceneStage_ <= 3)
            partnerScene_.timing.Tick(GetTickCount());
#endif

        // Live fallback from Host's 20Hz PlayerState: if CutsceneEvent(STOP) was ever lost or
        // arrived out of order, detect that Host is no longer in a cutscene after 2.5s so Partner
        // can NEVER get stuck forever on a black standby screen!
        if (policy::CutsceneStagePolicy::PreloadExpired(partnerStartConfirmed_, partnerPreloadMs_, nowMs)) {
            partnerCutsceneHostEnded_ = true;
        }
        if (partnerStartConfirmed_ && !partnerCutsceneHostEnded_ &&
            (nowMs - partnerCutsceneStartMs_) >= 3000u) {
            const bool hostGone =
                hostProbe_ && hostProbe_() == HostCutsceneProbeState::NotInCutscene;
            if (hostGone) {
                if (partnerHostNotInCutSinceMs_ == 0) {
                    partnerHostNotInCutSinceMs_ = nowMs;
                } else if (policy::CutsceneStagePolicy::ShouldFallbackUnlockFromHostFlag(
                               partnerHostNotInCutSinceMs_, nowMs)) {
                    partnerCutsceneHostEnded_ = true;
                    GCIV_LOG("WorldSync: Detected Host exited cutscene via PlayerState fallback -> unlocking Partner");
                    if (autoFollow_ && !pendingRegroupAfterCutscene_.active) {
                        // The lost STOP carried the place; the regroup goes to the Host's live position anyway.
                        float x = 0, y = 0, z = 0;
                        iv::GetCharCoordinates(localPed, &x, &y, &z);
                        ScheduleRegroup(x, y, z, 0, -2);
                    }
                }
            } else {
                partnerHostNotInCutSinceMs_ = 0;
            }
        } else {
            partnerHostNotInCutSinceMs_ = 0;
        }

        switch (partnerCutsceneStage_) {
            case 1: PrepareStoryProtagonist(nowMs, pid, localPed, studio); break;
            case 2: InitPartnerCutscene(nowMs, pid, studio); break;
            case 3: StartLoadedCutscene(nowMs, net); break;
            case 4: TickNativePlayback(nowMs); break;
            case 5: TickHostStandby(nowMs, pid); break;
            case 6: ClearPartnerCutscene(nowMs, pid); break;
            case 7: RestorePlayerControl(nowMs, pid, studio); break;
            case 8: FinishPartnerCutscene(nowMs, net, studio); break;
        }
        if (partnerScene_.maskTransition) {
            const auto alpha = policy::CutsceneStagePolicy::TransitionAlpha(
                partnerCutsceneStage_, partnerCutsceneStartMs_, GetTickCount());
            if (alpha) {
                iv::DrawRect(0.5f, 0.5f, 2.0f, 2.0f, 0, 0, 0, alpha);
            } else {
                partnerScene_.maskTransition = false;
                TraceStartup("mask-ended");
            }
        }
    }

private:
    struct PendingCutsceneRegroup {
        bool     active    = false;
        float    x = 0, y = 0, z = 0;
        uint32_t vehNetId  = 0;
        int8_t   seatIndex = -2;
    };

    struct CameFrom {
        bool     active = false;
        float    x = 0, y = 0, z = 0;
        uint32_t room = 0;
    };

    struct PartnerSceneLoad {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        uint32_t startedMs = 0;
        bool requested = false;
        bool pending = false;
        bool usesExtraRoom = false;
        bool maskTransition = false;
#ifdef GCIV_DEV_TELEMETRY
        policy::CutsceneLoadTiming timing;
#endif
    };

    void TraceStartup(const char* event) const {
#ifdef GCIV_DEV_TELEMETRY
        const auto& timing = partnerScene_.timing;
        GCIV_LOG("CutsceneLoad name=%s event=%s ms=%u ticks=%u maxGapMs=%u confirmed=%d",
                 partnerCutsceneName_.c_str(), event, static_cast<unsigned>(GetTickCount()),
                 static_cast<unsigned>(timing.ticks), static_cast<unsigned>(timing.maxGap),
                 partnerStartConfirmed_ ? 1 : 0);
#else
        (void)event;
#endif
    }

    void PrepareStoryProtagonist(uint32_t nowMs, iv::Player pid, iv::Ped localPed, CharStudio& studio) {
        const uint32_t storyModel = iv::Models::StoryProtagonistForEpisode(
            IVHooks::Instance().GetCurrentEpisodeMemory());
        if (policy::CutsceneStagePolicy::ShouldAbortPreloadStage(
                1, partnerCutsceneHostEnded_, HasQueuedCutscene())) {
            ReleaseStoryModel();
            partnerCutsceneReadyMs_ = nowMs + 100;
            partnerCutsceneStage_ = 7;
            return;
        }
        if (WaitForLocalPlayback()) return;
        if (partnerObservedLocalPlayback_) {
            partnerCutsceneStage_ = 5;
            return;
        }
        if (!iv::DoesCharExist(localPed) || iv::IsCharDead(localPed)) return;

        if (iv::IsCharInAnyCar(localPed)) {
            // Let the ped leave its vehicle before streaming or swapping models.
            if (policy::CutscenePlayerPolicy::CanPreparePed(
                    iv::IsScreenFadedIn(), iv::IsPlayerControlOn(pid), nowMs - partnerCutsceneStartMs_)) {
                // Beside the car, not on top of it: the ped would stand on the roof afterwards.
                float x = 0, y = 0, z = 0;
                iv::GetOffsetFromCharInWorldCoords(localPed, policy::CutscenePlayerPolicy::kCarExitOffsetM,
                                                   0.0f, 0.0f, &x, &y, &z);
                iv::WarpCharFromCarToCoord(localPed, x, y, policy::PedVerticalSyncPolicy::CenterZToFeetZ(z));
            }
            return;
        }

        if (!partnerCutsceneOwnsPlayer_) {
            partnerCutsceneOwnsPlayer_ = true;
            iv::SetPlayerInvincible(pid, true);
        }

        uint32_t curModel = 0;
        iv::GetCharModel(localPed, &curModel);
        if (curModel != storyModel) {
            if (!policy::CutscenePlayerPolicy::CanPreparePed(
                    iv::IsScreenFadedIn(), iv::IsPlayerControlOn(pid), nowMs - partnerCutsceneStartMs_)) return;
            if (partnerCutsceneStreamingStoryModel_ != storyModel) {
                ReleaseStoryModel();
                partnerCutsceneStreamingStoryModel_ = storyModel;
                iv::RequestModel(storyModel);
            }
            if (!iv::HasModelLoaded(storyModel)) {
                if (nowMs - partnerCutsceneStartMs_ >= 5000) {
                    GCIV_LOG("WorldSync: Story model load timed out before cutscene '%s' -> staying in standby",
                             partnerCutsceneName_.c_str());
                    ReleaseStoryModel();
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
            ReleaseStoryModel();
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
    }

    void InitPartnerCutscene(uint32_t nowMs, iv::Player pid, CharStudio& studio) {
        if (WaitForLocalPlayback()) return;
        const bool superseded = partnerCutsceneHostEnded_ || HasQueuedCutscene();
        if (superseded) {
            if (!FinishPartnerSceneLoad(nowMs, false)) return;
            partnerCutsceneReadyMs_ = nowMs + 100;
            partnerCutsceneStage_ = 7;
            return;
        }
        if (partnerObservedLocalPlayback_) {
            if (!FinishPartnerSceneLoad(nowMs, false)) return;
            partnerCutsceneStage_ = 5;
            return;
        }
        if (!partnerScene_.requested) RequestPartnerScene(nowMs);
        if (!FinishPartnerSceneLoad(nowMs, true)) return;
        if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0) return;
        // Re-apply Host's protagonist outfit after the 300ms wardrobe settle window right
        // before InitCutscene so GTA IV's cutscene actor clones Host's exact clothing.
        studio.ApplyHostWardrobeToLocalPed();
        iv::MakePlayerSafeForCutscene(pid);
        partnerControlSuppressed_ = true;
        TraceStartup("init-begin");
        iv::InitCutscene(partnerCutsceneName_.c_str());
        TraceStartup("init-end");
        partnerCutsceneStartMs_ = nowMs;
        partnerCutsceneStage_ = 3;
        GCIV_LOG("WorldSync: InitCutscene('%s') called on Partner (%s %.1f,%.1f,%.1f)",
                 partnerCutsceneName_.c_str(), partnerScene_.usesExtraRoom ? "script room" : "scene camera",
                 partnerScene_.x, partnerScene_.y, partnerScene_.z);
    }

    void StartLoadedCutscene(uint32_t nowMs, NetClient& net) {
        const bool loaded = iv::HasCutsceneLoaded();
        const bool superseded = partnerCutsceneHostEnded_ || HasQueuedCutscene();
#ifdef GCIV_DEV_TELEMETRY
        if (partnerScene_.timing.FirstLoaded(loaded)) TraceStartup("first-loaded");
#endif
        if (loaded && !superseded && !partnerStartConfirmed_) return;
        if (loaded && !superseded) {
            // Start cutscene cleanly with ZERO blocking LoadScene/LoadAllObjectsNow after StartCutscene()
            // so video and audio stay 100% in sync from frame 0!
            partnerCutscenePlaybackStarted_ = true;
            partnerCutsceneStage_ = 4;
            TraceStartup("start-begin");
            iv::StartCutscene();
            TraceStartup("start-end");
            iv::DoScreenFadeIn(350);
            partnerCutsceneStartMs_ = nowMs;
            partnerLastCutCamCheckMs_ = nowMs;
            GCIV_LOG("WorldSync: Partner cutscene '%s' PLAYING!", partnerCutsceneName_.c_str());
            telem::EmitEvent(net, partnerCutsceneX_, partnerCutsceneY_, partnerCutsceneZ_,
                             "CUT_PLAY %s", partnerCutsceneName_.c_str());
        } else if (loaded || nowMs - partnerCutsceneStartMs_ >= 7000) {
            if (!loaded) {
                GCIV_LOG("WorldSync: Partner cutscene '%s' load timed out (7s) -> staged cleanup",
                         partnerCutsceneName_.c_str());
                telem::EmitEvent(net, partnerCutsceneX_, partnerCutsceneY_, partnerCutsceneZ_,
                                 "CUT_LOAD_TO %s", partnerCutsceneName_.c_str());
            }
            partnerCutsceneReadyMs_ = nowMs + 100;
            partnerCutsceneStage_ = 6;
        }
    }

    void TickNativePlayback(uint32_t nowMs) {
        // Do NOT call LoadScene/StartLoadScene/LoadAllObjectsNow during active cutscene playback:
        // blocking streaming stalls the video thread while cutscene audio runs ahead!
        // Only activate an interior if the cutscene camera enters a new interior room.
        room_.TickPartner(nowMs, partnerCutsceneName_);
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
    }

    void TickHostStandby(uint32_t nowMs, iv::Player pid) {
        if (partnerCutsceneOwnsPlayer_ && !partnerObservedLocalPlayback_) {
            iv::SetPlayerControl(pid, false);
            partnerControlSuppressed_ = true;
        }
        if (partnerCutsceneHostEnded_ || HasQueuedCutscene()) {
            partnerCutsceneReadyMs_ = nowMs + 250;
            partnerCutsceneStage_ = 7;
        }
    }

    void ClearPartnerCutscene(uint32_t nowMs, iv::Player pid) {
        if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0) return;
        if (!policy::CutsceneStagePolicy::CanClearNativeCutscene(
                partnerCutscenePlaybackStarted_, iv::HasCutsceneFinished())) {
            partnerCutsceneFinishPendingMs_ = 0;
            partnerCutsceneStage_ = 4;
            return;
        }
        const int nextStage = policy::CutsceneStagePolicy::NextStageAfterClear(
            partnerCutsceneHostEnded_, HasQueuedCutscene());
        const bool waitHost = (nextStage == 5);
        partnerCutsceneStage_ = nextStage;
        partnerCutsceneReadyMs_ = nowMs + 500;
        partnerCutscenePlaybackStarted_ = false;
        iv::ClearCutscene();
        if (waitHost) {
            iv::DoScreenFadeOut(250);
            iv::SetPlayerControl(pid, false);
            partnerControlSuppressed_ = true;
            GCIV_LOG("WorldSync: Partner skipped early -> holding in standby until Host finishes cutscene");
            return;
        }
        GCIV_LOG("WorldSync: ClearCutscene() completed cleanly -> 500ms settle before MP restore");
    }

    void RestorePlayerControl(uint32_t nowMs, iv::Player pid, CharStudio& studio) {
        if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0 ||
            NativeSceneBlocksTeardown(nowMs)) return;
        ReleaseStoryModel();
        if (StartQueuedCutscene(nowMs, studio)) return;
        // Hand everything back whenever the mod took it, owner of the ped or not.
        if (policy::CutscenePlayerPolicy::NeedsPlayerRestore(partnerCutsceneOwnsPlayer_,
                                                             partnerControlSuppressed_)) {
            RestoreLocalPlayer(pid, partnerCutsceneOwnsPlayer_);
            iv::DoScreenFadeIn(350);
        }
        partnerCutsceneReadyMs_ = nowMs + 450;
        partnerCutsceneStage_ = 8;
    }

    void FinishPartnerCutscene(uint32_t nowMs, NetClient& net, CharStudio& studio) {
        if (static_cast<int32_t>(nowMs - partnerCutsceneReadyMs_) < 0 ||
            NativeSceneBlocksTeardown(nowMs)) return;
        partnerBusySinceMs_ = 0;
        partnerInCutscene_ = false;
        partnerCutsceneStage_ = 0;
        partnerCutsceneName_.clear();
        partnerCutsceneFinishPendingMs_ = 0;
        partnerCutsceneOwnsPlayer_ = false;
        ScriptEnvSync::Instance().FlushDeferredPartnerIplRemovals();
        if (StartQueuedCutscene(nowMs, studio)) return;
        if (partnerCutsceneSwappedModel_ && !net.IsHost()) {
            studio.RestoreLocalProfileAfterCutscene();
            // Kept apart: a pending regroup counts as part of the scene, which blocks the change of body.
            heldRegroup_ = pendingRegroupAfterCutscene_;
            heldSinceMs_ = nowMs;
            pendingRegroupAfterCutscene_.active = false;
        } else {
            studio.SetCutsceneLock(false);
        }
        partnerCutsceneSwappedModel_ = false;
        BeginPendingRegroup(nowMs);
        GCIV_LOG("WorldSync: Cutscene teardown & regroup complete");
    }

    bool HasQueuedCutscene() const { return !queuedCutscene_.name.empty(); }

    void QueueCutscene(const std::string& name, float x, float y, float z, bool confirmed) {
        queuedCutscene_ = {name, x, y, z, confirmed};
        GCIV_LOG("WorldSync: Queued cutscene %s '%s' behind '%s'",
                 confirmed ? "start" : "preload", name.c_str(), partnerCutsceneName_.c_str());
    }

    bool StartQueuedCutscene(uint32_t nowMs, CharStudio& studio) {
        if (!HasQueuedCutscene()) return false;
        const auto cutscene = std::move(queuedCutscene_);
        queuedCutscene_ = {};
        StartSequence(cutscene.name, cutscene.x, cutscene.y, cutscene.z,
                      studio, nowMs, cutscene.confirmed);
        if (policy::CutsceneStagePolicy::MaskQueuedScene(
                cutscene.name, partnerCutsceneOwnsPlayer_, iv::IsScreenFadedOut())) {
            partnerScene_.maskTransition = true;
            TraceStartup("masked-fade-in");
            iv::DoScreenFadeIn(350);
        }
        return true;
    }

    void ResetHostMonitor() {
        hostCutsceneEndPendingMs_ = 0;
        hostCutsceneActive_ = false;
        hostCutsceneName_.clear();
        hostPreloadName_.clear();
    }

    void EndPartnerPlayback() {
        partnerCutsceneHostEnded_ = true;
        queuedCutscene_ = {};
        pendingRegroupAfterCutscene_ = {};
        heldRegroup_ = {};
    }

    static bool IsNativeCutsceneBusy() {
        if (iv::HasCutsceneLoaded() && !iv::HasCutsceneFinished()) return true;
        return !IVHooks::Instance().GetCurrentCutsceneName().empty();
    }

    // Teardown waits for the native scene to clear, but never forever: a scene still
    // reported busy long after our own clear would keep the Partner frozen.
    bool NativeSceneBlocksTeardown(uint32_t nowMs) {
        if (!IsNativeCutsceneBusy()) {
            partnerBusySinceMs_ = 0;
            return false;
        }
        if (partnerBusySinceMs_ == 0) partnerBusySinceMs_ = (nowMs != 0u) ? nowMs : 1u;
        if (!policy::CutscenePlayerPolicy::ShouldStopWaitingForNative(
                partnerObservedLocalPlayback_, nowMs - partnerBusySinceMs_)) return true;
        GCIV_LOG("WorldSync: Native cutscene state still busy after %ums -> releasing Partner anyway",
                 static_cast<unsigned>(nowMs - partnerBusySinceMs_));
        // Our own teardown is over: a scene still "loaded" but never finished would
        // keep reporting playback, so clear it either way.
        if (iv::HasCutsceneLoaded() || iv::HasCutsceneFinished()) iv::ClearCutscene();
        return false;
    }

    // Undo everything the cutscene setup may have changed on the local player.
    void RestoreLocalPlayer(iv::Player pid, bool ownsPlayer) {
        if (ownsPlayer) iv::SetPlayerInvincible(pid, false);
        iv::SetPlayerControl(pid, true);
        iv::SetCameraControlsDisabledWithPlayerControls(false);
        const iv::Ped ped = iv::GetLocalPlayerPed();
        if (iv::DoesCharExist(ped)) {
            LeaveScene(ped);
            iv::FreezeCharPosition(ped, false);
            iv::SetCharCollision(ped, true);
            iv::SetCharVisible(ped, true);
        }
        partnerControlSuppressed_ = false;
    }

    bool WaitForLocalPlayback() {
        if (!IsNativeCutsceneBusy()) return false;
        if (!partnerObservedLocalPlayback_ &&
            IVHooks::Instance().GetCurrentCutsceneName() == partnerCutsceneName_) {
            partnerObservedLocalPlayback_ = true;
            GCIV_LOG("WorldSync: Partner's local script is already playing '%s'",
                     partnerCutsceneName_.c_str());
        }
        return true;
    }

    void ReleaseStoryModel() {
        if (partnerCutsceneStreamingStoryModel_ == 0) return;
        iv::MarkModelAsNoLongerNeeded(partnerCutsceneStreamingStoryModel_);
        partnerCutsceneStreamingStoryModel_ = 0;
    }

    void BeginPendingRegroup(uint32_t nowMs) {
        if (!pendingRegroupAfterCutscene_.active) return;
        const PendingCutsceneRegroup rg = pendingRegroupAfterCutscene_;
        pendingRegroupAfterCutscene_.active = false;
        if (beginRegroup_) beginRegroup_(rg.x, rg.y, rg.z, rg.vehNetId, rg.seatIndex, nowMs);
    }

    // The preload only knew where the Host stood. True: the scene is somewhere else, and that is noted.
    static bool CorrectPlace(float x, float y, float z, float& px, float& py, float& pz) {
        using Room = policy::CutsceneRoomPolicy;
        if (!Room::HasSceneAnchor(x, y, z) || Room::IsNearScene(x, y, z, px, py, pz)) return false;
        px = x; py = y; pz = z;
        return true;
    }

    // The place of a scene is a camera in mid-air, or a house he has no business in. Before he is let go he is
    // put where he will be: with the Host if he follows him, else where he was.
    void LeaveScene(iv::Ped me) {
        if (!cameFrom_.active) return;
        const auto& follow = pendingRegroupAfterCutscene_;
        // Beside the Host's car, not in it: the regroup seats him.
        const CameFrom to = follow.active ? CameFrom{true, follow.x + (follow.vehNetId ? 3.0f : 0.0f), follow.y, follow.z, 0u} : cameFrom_;
        cameFrom_ = {};
        iv::LoadScene(to.x, to.y, to.z);
        iv::RequestCollisionAtPosn(to.x, to.y, to.z);
        iv::SetCharCoordinatesNoOffset(me, to.x, to.y, to.z);
        uint32_t house = 0;
        iv::GetInteriorAtCoords(to.x, to.y, to.z, &house);
        if (house != 0 && to.room != 0) {
            iv::ActivateInterior(house, true);
            iv::SetCharRoomKey(me, to.room);
        }
        GCIV_LOG("WorldSync: left the scene for (%.1f,%.1f,%.1f)%s", to.x, to.y, to.z, follow.active ? " with the Host" : ", where he was");
    }

    // From across the town the Partner saw the actors without their room. After the scene he is brought to the
    // Host anyway. Held still, because the ground there may not be loaded yet; RestoreLocalPlayer lets him go.
    void BringToScene(float x, float y, float z) {
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (!partnerCutsceneOwnsPlayer_ || !iv::DoesCharExist(me) || iv::IsCharInAnyCar(me)) return;
        float mx = 0, my = 0, mz = 0;
        iv::GetCharCoordinates(me, &mx, &my, &mz);
        if (!policy::CutsceneRoomPolicy::BringToScene(x, y, z, mx, my, mz)) return;
        partnerControlSuppressed_ = true; // so that he is let go however this ends
        if (!cameFrom_.active) cameFrom_ = {true, mx, my, mz, iv::GetCharRoomKey(me)};
        iv::FreezeCharPosition(me, true);
        iv::SetCharCoordinatesNoOffset(me, x, y, z);
        GCIV_LOG("WorldSync: brought to the scene at (%.1f,%.1f,%.1f) from (%.1f,%.1f,%.1f)", x, y, z, mx, my, mz);
    }

    void RequestPartnerScene(uint32_t nowMs) {
        auto& scene = partnerScene_;
        scene.x = partnerCutsceneX_; scene.y = partnerCutsceneY_; scene.z = partnerCutsceneZ_;
        scene.usesExtraRoom = ScriptEnvSync::Instance().TakePartnerExtraRoomNear(scene.x, scene.y, scene.z);
        scene.startedMs = nowMs;
        scene.requested = true;

        const float x = scene.x, y = scene.y, z = scene.z;
        const bool hasAnchor = policy::CutsceneRoomPolicy::HasSceneAnchor(x, y, z);
        iv::SetCutsceneExtraRoomPos(hasAnchor ? x : 0.0f, hasAnchor ? y : 0.0f, hasAnchor ? z : 0.0f);
        if (!hasAnchor) return;
        BringToScene(x, y, z);
        iv::RequestCollisionAtPosn(x, y, z);
        uint32_t intr = 0;
        iv::GetInteriorAtCoords(x, y, z, &intr);
        if (intr != 0) {
            iv::ActivateInterior(intr, true);
        }
        TraceStartup("scene-request-begin");
        iv::StartLoadScene(x, y, z);
        TraceStartup("scene-request-end");
        scene.pending = true;
    }

    bool FinishPartnerSceneLoad(uint32_t nowMs, bool needScene) {
        auto& scene = partnerScene_;
        if (!scene.pending) return true;

        // GTA IV CE's START_LOAD_SCENE stores these coordinates at image RVA
        // 0xEB4180. It can reject a request while another load is in progress.
        // Only advance the staged loader when it is still loading our position.
        float anchor[3]{};
        const uintptr_t base = IVHooks::Instance().GetExeBase();
        const bool ownsRequest = base != 0u &&
            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(base + 0xEB4180u),
                              anchor, sizeof(anchor), nullptr) &&
            anchor[0] == scene.x && anchor[1] == scene.y && anchor[2] == scene.z;
        const bool loaded = ownsRequest && iv::UpdateLoadScene();
        using Progress = policy::CutsceneRoomPolicy::LoadProgress;
        const auto progress = policy::CutsceneRoomPolicy::AfterStagedLoadUpdate(
            ownsRequest, loaded, scene.startedMs, nowMs);
        if (progress == Progress::Wait) return false;
        scene.pending = false;
        if (progress == Progress::LoadSynchronously && needScene) {
            TraceStartup("fallback-begin");
            iv::LoadScene(scene.x, scene.y, scene.z);
            iv::LoadAllObjectsNow();
            TraceStartup("fallback-end");
        } else if (needScene) {
            TraceStartup("scene-ready");
        }
        return true;
    }

    void StartSequence(const std::string& reqName, float x, float y, float z,
                       CharStudio& studio, uint32_t nowMs, bool confirmed = true) {
        ReleaseStoryModel();
        partnerCutsceneName_    = reqName;
        partnerCutsceneX_       = x;
        partnerCutsceneY_       = y;
        partnerCutsceneZ_       = z;
        partnerCutsceneStartMs_ = nowMs;
        partnerPreloadMs_ = nowMs;
        partnerStartConfirmed_ = confirmed;
        partnerCutsceneReadyMs_ = nowMs;
        partnerObservedLocalPlayback_ = false;
        partnerBusySinceMs_ = 0;
        partnerHostNotInCutSinceMs_ = 0;
        partnerCutsceneFinishPendingMs_ = 0;
        partnerCutsceneStage_   = 1;
        partnerScene_          = {};
        partnerCutsceneHostEnded_ = false;
        partnerLastCutCamCheckMs_ = 0;
        partnerInCutscene_      = true;
        studio.SetCutsceneLock(true);

        GCIV_LOG("WorldSync: %s synced cutscene '%s' at (%.1f,%.1f,%.1f)",
                 confirmed ? "Preparing" : "Preloading", reqName.c_str(), x, y, z);
        if (notify_) notify_(std::string("Syncing cutscene: ") + reqName);
    }

    void SendPreload(NetClient& net, const std::string& name, iv::Ped localPed) {
        if (!policy::CutsceneNamePolicy::IsValidCutsceneName(name.c_str())) return;
        CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        iv::GetCharCoordinates(localPed, &cmd.x, &cmd.y, &cmd.z);
        ScriptEnvSync::Instance().FreshExtraRoom(name, GetTickCount(), cmd.x, cmd.y, cmd.z);
        policy::CutsceneRoomPolicy::ApplyPreloadAnchor(name, cmd.x, cmd.y, cmd.z);
        if (!policy::CutsceneRoomPolicy::HasSceneAnchor(cmd.x, cmd.y, cmd.z)) return;
        ScriptEnvSync::Instance().BindHostExtraRoomToCutscene(name);
        ScriptEnvSync::Instance().ReplayToPartners(net, 0);
        std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:CPRE:%s", name.c_str());
        net.SendReliable(MsgType::CoopCmd, cmd);
        hostPreloadName_ = name;
        GCIV_LOG("WorldSync: Host offered cutscene preload '%s'", name.c_str());
    }

    AllocVehNetIdFn     allocVehNetId_;
    BeginRegroupFn      beginRegroup_;
    NotifyFn            notify_;
    CancelFadeRegroupFn cancelFadeRegroup_;
    HostCutsceneProbeFn hostProbe_;

    bool        hostCutsceneActive_ = false;
    std::string hostCutsceneName_;
    std::string hostPreloadName_;
    uint32_t    hostCutsceneEndPendingMs_ = 0;

    bool        partnerInCutscene_ = false;
    int         partnerCutsceneStage_ = 0;
    uint32_t    partnerCutsceneStartMs_ = 0;
    uint32_t    partnerCutsceneReadyMs_ = 0;
    uint32_t    partnerCutsceneFinishPendingMs_ = 0;
    uint32_t    partnerHostNotInCutSinceMs_ = 0;
    uint32_t    partnerCutsceneStreamingStoryModel_ = 0;
    uint32_t    partnerPreloadMs_ = 0;
    bool        partnerStartConfirmed_ = false;
    bool        partnerObservedLocalPlayback_ = false;
    bool        partnerCutsceneOwnsPlayer_ = false;
    bool        partnerControlSuppressed_ = false;
    uint32_t    partnerBusySinceMs_ = 0;
    bool        partnerCutscenePlaybackStarted_ = false;
    SceneRoomSync room_;
    CameFrom    cameFrom_{}; // where he was before BringToScene
    bool        partnerCutsceneSwappedModel_ = false;
    bool        partnerCutsceneHostEnded_ = false;
    PartnerSceneLoad partnerScene_{};
    float       partnerCutsceneX_ = 0, partnerCutsceneY_ = 0, partnerCutsceneZ_ = 0;
    std::string partnerCutsceneName_;
    uint32_t    partnerLastCutCamCheckMs_ = 0;

    struct QueuedCutscene {
        std::string name;
        float x = 0.0f, y = 0.0f, z = 0.0f;
        bool confirmed = false;
    };
    QueuedCutscene queuedCutscene_;

    PendingCutsceneRegroup pendingRegroupAfterCutscene_{};
    bool autoFollow_ = false;
    PendingCutsceneRegroup heldRegroup_{};
    uint32_t heldSinceMs_ = 0;
    policy::LatestSequence eventOrder_;
};

} // namespace gciv
