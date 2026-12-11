#pragma once

#include "sync_policies.hpp"

namespace gciv::policy {

// ---------------------------------------------------------------------------
// CutsceneStagePolicy: pure rules for the crash-free 8-stage partner cutscene
// state machine (abort preload, choose the post-teardown stage, and the
// wrap-safe Host-flag fallback unlock).
// ---------------------------------------------------------------------------
struct CutsceneStagePolicy {
    static bool IsNativePlayback(bool loaded, bool finished) {
        return loaded && !finished;
    }

    static bool PreloadExpired(bool startConfirmed, uint32_t preloadMs, uint32_t nowMs) {
        return !startConfirmed && nowMs - preloadMs >= 7000u;
    }

    static bool ShouldAbortPreloadStage(int stage, bool hostEnded, bool hasQueuedNext) {
        return (stage == 1 || stage == 2 || stage == 3) && hostEnded && !hasQueuedNext;
    }

    static bool ShouldQueueReplacement(int stage) {
        return stage == 3 || stage == 4 || stage == 6 || stage == 7 || stage == 8;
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
