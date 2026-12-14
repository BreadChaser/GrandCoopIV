#pragma once
// Grand Coop IV - when a Partner may report its worn outfit / weapon loadout to the server
// (portable, no game headers). The saved copy must only ever follow a stable, Partner-chosen
// state: never a transient one from a death, cutscene, model swap or fade.

#include "loadout_codec.hpp"

#include <cstdint>

namespace gciv::policy {

// Reports only when the observed value stayed unchanged for kStableMs and differs from the
// baseline (what the server already has), and at most once every kMinGapMs.
class ChangeDebouncer {
public:
    static constexpr uint32_t kStableMs       = 2500u;  // value must hold still this long
    static constexpr uint32_t kMinGapMs       = 5000u;  // minimum time between two reports
    static constexpr uint32_t kShrinkStableMs = 20000u; // losing weapons needs a much longer hold

    void Reset() { haveCandidate_ = false; sent_ = false; }

    // Call on every poll. Returns true exactly once per accepted change; the caller then sends
    // and stores `hash` as its new baseline.
    bool Update(uint32_t nowMs, bool safe, uint32_t hash, uint32_t baseline, uint32_t stableMs = kStableMs) {
        if (!safe || hash == baseline) { haveCandidate_ = false; return false; }
        if (!haveCandidate_ || hash != candidate_) {
            haveCandidate_ = true;
            candidate_     = hash;
            sinceMs_       = nowMs;
            return false;
        }
        if (static_cast<int32_t>(nowMs - sinceMs_) < static_cast<int32_t>(stableMs)) return false;
        if (sent_ && static_cast<int32_t>(nowMs - lastSentMs_) < static_cast<int32_t>(kMinGapMs)) return false;
        sent_           = true;
        lastSentMs_     = nowMs;
        haveCandidate_  = false;
        return true;
    }

private:
    bool     haveCandidate_ = false;
    uint32_t candidate_     = 0;
    uint32_t sinceMs_       = 0;
    bool     sent_          = false;
    uint32_t lastSentMs_    = 0;
};

struct PersistSafety {
    static constexpr uint32_t kQuietMs = 5000u; // after a model swap or cutscene

    struct Inputs {
        bool     connected        = false;
        bool     isHost           = false;
        bool     pedExists        = false;
        bool     dead             = false;
        bool     cutsceneActive   = false;
        bool     modelSwapPending = false;
        bool     loadscreen       = false;
        bool     screenFadedIn    = false;
        bool     controlOn        = false;
        uint32_t msSinceDisturbance = 0; // since the last model swap, cutscene or pending swap
    };

    // Only Partners report, and only while everything is calm.
    static bool SafeToReport(const Inputs& in) {
        return in.connected && !in.isHost && in.pedExists && !in.dead && !in.cutsceneActive &&
               !in.modelSwapPending && !in.loadscreen && in.screenFadedIn && in.controlOn &&
               in.msSinceDisturbance >= kQuietMs;
    }
};

struct LoadoutReportPolicy {
    // An empty loadout is never reported (it is how a wipe or a model swap looks).
    static bool CanReport(const Loadout& cur) { return !cur.Empty(); }

    // Losing a weapon the server has saved must hold much longer than a normal change.
    static uint32_t StableMs(const Loadout& cur, const Loadout& saved) {
        return cur.CoversAll(saved) ? ChangeDebouncer::kStableMs : ChangeDebouncer::kShrinkStableMs;
    }
};

struct OutfitPolicy {
    static constexpr size_t kComps = 11;

    static uint32_t Hash(const uint8_t draw[kComps], const uint8_t tex[kComps]) {
        uint32_t h = 2166136261u;
        for (size_t i = 0; i < kComps; ++i) {
            h ^= draw[i]; h *= 16777619u;
            h ^= tex[i];  h *= 16777619u;
        }
        return h;
    }

    // How the game shows a stored value: out-of-range drawables/textures wrap (same rule as
    // CharStudio::ApplyProfileToPed), so a profile value above the model's range is not a change.
    static uint8_t Wrap(uint8_t stored, uint32_t count) {
        return count == 0 ? 0 : static_cast<uint8_t>(static_cast<uint32_t>(stored) % count);
    }
};

} // namespace gciv::policy
