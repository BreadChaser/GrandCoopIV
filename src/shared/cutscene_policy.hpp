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

} // namespace gciv::policy
