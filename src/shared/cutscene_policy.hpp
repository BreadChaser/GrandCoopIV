#pragma once

#include "sync_policies.hpp"

#include <string_view>

namespace gciv::policy {

// Partner startup diagnostics. Reset for each new scene, including queued ones.
struct CutsceneLoadTiming {
    uint32_t lastTick = 0;
    uint32_t maxGap = 0;
    uint32_t ticks = 0;
    bool loaded = false;

    void Tick(uint32_t now) {
        if (ticks && now - lastTick > maxGap) maxGap = now - lastTick;
        lastTick = now;
        ++ticks;
    }

    bool FirstLoaded(bool ready) {
        if (!ready || loaded) return false;
        loaded = true;
        return true;
    }
};

// ---------------------------------------------------------------------------
// CutsceneStagePolicy: pure rules for the crash-free 8-stage partner cutscene
// state machine (abort preload, choose the post-teardown stage, and the
// wrap-safe Host-flag fallback unlock).
// ---------------------------------------------------------------------------
struct CutsceneStagePolicy {
    // Native blackout throttles streaming between the two Faustin scenes.
    // Keep the display covered while the basement becomes visible.
    static bool MaskQueuedScene(std::string_view name, bool ownsPlayer, bool fadedOut) {
        return ownsPlayer && fadedOut && name == "FAU1_B";
    }

    static uint32_t TransitionAlpha(int stage, uint32_t playbackMs, uint32_t nowMs) {
        if (stage >= 1 && stage <= 3) return 255u;
        const uint32_t elapsed = nowMs - playbackMs;
        if (stage != 4 || elapsed >= 1250u) return 0;
        return elapsed <= 950u ? 255u : (1250u - elapsed) * 255u / 300u;
    }

    // Scripted weather may change after loading. Leave preload and teardown alone.
    static bool SyncPlaybackWeather(bool playing, bool ending, uint32_t current, uint32_t host) {
        return playing && !ending && current != host && host <= 9u;
    }

    static bool IsNativePlayback(bool loaded, bool finished) {
        return loaded && !finished;
    }

    static bool PreloadExpired(bool startConfirmed, uint32_t preloadMs, uint32_t nowMs) {
        return !startConfirmed && nowMs - preloadMs >= 7000u;
    }

    static bool CanAcceptPreload(bool partnerBusy, bool hostEnded, int stage) {
        return !partnerBusy || (hostEnded && stage >= 4);
    }

    static bool CanEndHostCutscene(bool namedReplacement, uint32_t pendingSinceMs, uint32_t nowMs) {
        return namedReplacement || nowMs - pendingSinceMs >= 1500u;
    }

    static bool ShouldAbortPreloadStage(int stage, bool hostEnded, bool hasQueuedNext) {
        return (stage == 1 || stage == 2 || stage == 3) && hostEnded && !hasQueuedNext;
    }

    static bool ShouldQueueReplacement(int stage, bool hasQueuedNext = false) {
        // Standby can receive STOP A, preload B, START C in one tick. Replace
        // B in the queue or its pending load will supersede C during init.
        return hasQueuedNext || stage == 3 || stage == 4 || stage == 6 || stage == 7 || stage == 8;
    }

    static bool CanClearNativeCutscene(bool playbackStarted, bool nativeFinished) {
        return !playbackStarted || nativeFinished;
    }

    // Stage 5 = hold for Host, Stage 7 = restore MP / start queued cutscene.
    static int NextStageAfterClear(bool hostEnded, bool hasQueuedNext) {
        return (!hostEnded && !hasQueuedNext) ? 5 : 7;
    }

    static bool ShouldFallbackUnlockFromHostFlag(uint32_t hostNotInCutSinceMs, uint32_t nowMs,
                                                 uint32_t thresholdMs = 2500u) {
        if (hostNotInCutSinceMs == 0) return false;
        return TimeDiffMs(nowMs, hostNotInCutSinceMs) >= static_cast<int32_t>(thresholdMs);
    }
};

// ---------------------------------------------------------------------------
// CutscenePlayerPolicy: how the Partner's own ped is prepared for and handed
// back after a synced cutscene. These rules keep a seated or distant Partner
// from stalling before the scene or staying frozen after it.
// ---------------------------------------------------------------------------
struct CutscenePlayerPolicy {
    static constexpr uint32_t kControlWaitMs = 1500u;      // stop waiting for player control
    static constexpr uint32_t kFadeWaitMs = 4000u;         // stop waiting for a faded-in screen
    static constexpr uint32_t kNativeBusyReleaseMs = 5000u; // stop waiting for a stuck native scene
    static constexpr float kCarExitOffsetM = 2.5f;         // leave the car beside it, never on the roof

    // The ped may be moved out of its car or re-modelled. Normally this waits for the
    // screen and player control, but a control flag left off (seat/regroup/menu code)
    // must never hold the scene on a car roof forever.
    static bool CanPreparePed(bool fadedIn, bool controlOn, uint32_t waitedMs) {
        if (fadedIn && controlOn) return true;
        return waitedMs >= kControlWaitMs && (fadedIn || waitedMs >= kFadeWaitMs);
    }

    // Control, camera, physics and visibility are handed back whenever the mod took
    // anything, not only when it also swapped the model.
    static bool NeedsPlayerRestore(bool ownsPlayer, bool controlSuppressed) {
        return ownsPlayer || controlSuppressed;
    }

    // Script-owned scenes are waited for; a native scene that never reports finished
    // after the mod's own teardown must not hold the Partner frozen.
    static bool ShouldStopWaitingForNative(bool localScriptOwnsScene, uint32_t busyMs) {
        return !localScriptOwnsScene && busyMs >= kNativeBusyReleaseMs;
    }
};

// ---------------------------------------------------------------------------
// CutsceneHudPolicy: hotkeys pressed while a cutscene hides the co-op HUD are
// remembered so the player gets one short note afterwards, not a silent miss.
// ---------------------------------------------------------------------------
struct CutsceneHudPolicy {
    static bool ShouldNoteIgnoredKeys(bool hudHidden, bool ignoredKeyPending) {
        return !hudHidden && ignoredKeyPending;
    }
};

// ---------------------------------------------------------------------------
// WingmanRequestPolicy: feedback rules for F8 Wingman requests and the
// full-vehicle hint toast.
// ---------------------------------------------------------------------------
struct WingmanRequestPolicy {
    static constexpr uint32_t kRequestWindowMs = 6500u; // Host spawn (5s) + seat setup

    enum class Press { Send, AlreadyOnTheWay };

    static bool RequestInFlight(uint32_t sentMs, uint32_t nowMs) {
        return sentMs != 0u && nowMs - sentMs < kRequestWindowMs;
    }

    static Press OnF8(bool seatPending, uint32_t sentMs, uint32_t nowMs) {
        return (seatPending || RequestInFlight(sentMs, nowMs)) ? Press::AlreadyOnTheWay : Press::Send;
    }

    // The Host never answered within the window.
    static bool RequestUnanswered(uint32_t sentMs, uint32_t nowMs) {
        return sentMs != 0u && nowMs - sentMs >= kRequestWindowMs;
    }

    // "Host's vehicle is full" is shown once per Host vehicle.
    static bool ShouldShowFullHint(uint32_t lastHintNetId, uint32_t hostVehNetId) {
        return hostVehNetId != 0u && hostVehNetId != lastHintNetId;
    }
};

struct CutsceneRoomPolicy {
    enum class LoadProgress { Wait, Ready, LoadSynchronously };

    static LoadProgress AfterStagedLoadUpdate(bool ownsRequest, bool loaded,
                                               uint32_t startedMs, uint32_t nowMs) {
        if (!ownsRequest) return LoadProgress::LoadSynchronously;
        if (loaded) return LoadProgress::Ready;
        return nowMs - startedMs < 1800u ? LoadProgress::Wait : LoadProgress::LoadSynchronously;
    }

    static bool HasSceneAnchor(float x, float y, float z) {
        return WireSanitizer::IsValidWorldPos(x, y, z) &&
               (std::fabs(x) > 0.5f || std::fabs(y) > 0.5f || std::fabs(z) > 0.5f);
    }

    static void ApplyPreloadAnchor(std::string_view name, float& x, float& y, float& z) {
        struct Anchor { std::string_view name; float x, y, z; };
        // These cutscenes use a script streaming point away from the Host's ped.
        static constexpr Anchor anchors[] = {{"FAU1_B", 1329.143f, -846.5187f, 7.1105f}};
        for (const auto& anchor : anchors) {
            if (name != anchor.name) continue;
            x = anchor.x;
            y = anchor.y;
            z = anchor.z;
            return;
        }
    }

    // A script that names the scene's room right before the scene means this one, however far away the Host still
    // stands. An older room may belong to another scene. The Partner stood in the open city without the room.
    static constexpr uint32_t kFreshRoomMs = 5000u;
    static bool RoomIsForScene(bool known, uint32_t namedMs, uint32_t nowMs) {
        return known && nowMs - namedMs <= kFreshRoomMs;
    }

    // The game creates the inside of a house only for a player who is near it.
    static constexpr float kAtSceneM = 60.0f;
    static bool BringToScene(float sceneX, float sceneY, float sceneZ, float x, float y, float z) {
        if (!HasSceneAnchor(sceneX, sceneY, sceneZ)) return false;
        const float dx = sceneX - x, dy = sceneY - y, dz = sceneZ - z;
        return dx * dx + dy * dy + dz * dz > kAtSceneM * kAtSceneM;
    }

    static bool IsNearScene(float sceneX, float sceneY, float sceneZ,
                            float roomX, float roomY, float roomZ) {
        if (!HasSceneAnchor(sceneX, sceneY, sceneZ) || !HasSceneAnchor(roomX, roomY, roomZ)) {
            return false;
        }
        constexpr float maxRoomDistance = 150.0f;
        const float dx = sceneX - roomX, dy = sceneY - roomY, dz = sceneZ - roomZ;
        return dx * dx + dy * dy + dz * dz <= maxRoomDistance * maxRoomDistance;
    }
};

// ---------------------------------------------------------------------------
// CutsceneNamePolicy: rejects malformed/non-printable cutscene names from
// wire packets before they can ever reach GTA IV's native cutscene loader.
// ---------------------------------------------------------------------------
struct CutsceneNamePolicy {
    static constexpr size_t kMaxNameLen = 47;

    static bool IsValidCutsceneName(const char* name) {
        if (!name || name[0] == '\0') return false;
        size_t len = 0;
        for (; name[len] != '\0'; ++len) {
            if (len >= kMaxNameLen) return false;
            unsigned char ch = static_cast<unsigned char>(name[len]);
            if (ch < 0x21u || ch > 0x7Eu) return false; // printable non-space ASCII only
            if (ch == '/' || ch == '\\') return false;  // reject path traversal
            if (ch == '.' && len > 0 && name[len - 1] == '.') return false;
        }
        return len > 0;
    }
};

// A mission often moves the Host right after a scene (out onto the street), and the Partner may skip it
// seconds later. He is brought to where the Host is by then, not to where the scene ended.
struct CutsceneRegroupPolicy {
    // He wears the protagonist's body in the scene, and nobody can change bodies in a vehicle: regrouped
    // straight onto the Host's bike he stayed Niko for the whole ride. So the change comes first.
    static constexpr uint32_t kBodyWaitMs = 4000;
    static constexpr bool Hold(bool ownBody, uint32_t heldMs) { return !ownBody && heldMs < kBodyWaitMs; }

    static constexpr uint32_t kFreshMs = 2000;
    static constexpr bool UseLiveHost(bool hostKnown, bool hostInCutscene, bool validPos, uint32_t stateAgeMs) {
        return hostKnown && !hostInCutscene && validPos && stateAgeMs <= kFreshMs;
    }
};

} // namespace gciv::policy
