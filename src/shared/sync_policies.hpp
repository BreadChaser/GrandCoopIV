#pragma once

// Pure, portable sync policies shared by the server and both client roles.
// No game or platform headers: compiles on Linux g++ and Windows MinGW alike.

#include "protocol.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace gciv {
namespace policy {

// A remote ped that is ducking or taking cover should visually duck so it
// hides behind cover instead of standing bolt upright.
inline bool ShouldRemotePedDuck(uint32_t playerFlags) {
    return (playerFlags & (PF_DUCKING | PF_IN_COVER)) != 0;
}

// Wrap-safe unsigned 32-bit millisecond timestamp comparison.
// Negative when `a` is before `b`, positive when `a` is after `b`
// (valid for differences below 2^31 ms, i.e. ~24.9 days).
inline int32_t TimeDiffMs(uint32_t a, uint32_t b) {
    return static_cast<int32_t>(a - b);
}

inline float Clamp01(float v) {
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

inline float ClampMs(uint32_t deltaMs, uint32_t maxMs) {
    int32_t d = static_cast<int32_t>(deltaMs);
    if (d <= 0) return 0.0f;
    if (static_cast<uint32_t>(d) > maxMs) return static_cast<float>(maxMs);
    return static_cast<float>(d);
}

// ---------------------------------------------------------------------------
// WireSanitizer: portable guards for values that arrive over the wire and are
// then handed straight to GTA IV natives. A single NaN/Inf/out-of-world coord
// or degenerate quaternion can crash the engine instantly, so every incoming
// packet boundary funnels through these checks.
// ---------------------------------------------------------------------------
struct WireSanitizer {
    static bool IsFinite(float v) {
        return std::isfinite(v);
    }

    static bool IsValidWorldPos(float x, float y, float z) {
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
               std::fabs(x) <= 12000.0f && std::fabs(y) <= 12000.0f &&
               z >= -500.0f && z <= 4000.0f;
    }

    static bool IsValidVelocity(float vx, float vy, float vz) {
        if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz)) return false;
        return (vx * vx + vy * vy + vz * vz) <= (400.0f * 400.0f);
    }

    static bool SanitizeQuat(float& qx, float& qy, float& qz, float& qw) {
        if (!std::isfinite(qx) || !std::isfinite(qy) ||
            !std::isfinite(qz) || !std::isfinite(qw)) {
            qx = 0.0f; qy = 0.0f; qz = 0.0f; qw = 1.0f;
            return false;
        }
        float lenSq = qx * qx + qy * qy + qz * qz + qw * qw;
        if (lenSq < 1e-12f) {
            qx = 0.0f; qy = 0.0f; qz = 0.0f; qw = 1.0f;
            return false;
        }
        float inv = 1.0f / std::sqrt(lenSq);
        qx *= inv; qy *= inv; qz *= inv; qw *= inv;
        return true;
    }

    static float SanitizeFinite(float v, float fallback, float lo, float hi) {
        if (!std::isfinite(v)) return fallback;
        return (v < lo) ? lo : ((v > hi) ? hi : v);
    }
};

// ---------------------------------------------------------------------------
// SnapshotRing: render-delayed snapshot buffer with interpolation, bounded
// extrapolation and teleport-snap detection. Wrap-safe on 32-bit timestamps.
// ---------------------------------------------------------------------------
template <typename T, std::size_t Capacity = 8>
class SnapshotRing {
public:
    using ValueType = T;

    uint32_t renderDelayMs    = 90;
    float    maxExtrapSec     = 0.15f;
    float    teleportSnapDist = 18.0f;

    void Clear() {
        count_ = 0;
        head_  = 0;
    }

    std::size_t Size() const { return count_; }
    bool HasSamples() const { return count_ > 0; }

    bool Latest(T& out) const {
        if (count_ == 0) return false;
        out = buf_[(head_ + Capacity - 1) % Capacity].value;
        return true;
    }

    void Push(const T& sample, uint32_t recvMs) {
        Entry& e   = buf_[head_];
        e.value    = sample;
        e.timeMs   = recvMs;
        head_      = (head_ + 1) % Capacity;
        if (count_ < Capacity) ++count_;
    }

    // Sample the pose to render at `nowMs - renderDelayMs`.
    // Bracketing pair -> alpha in [0,1], no extrapolation.
    // Past newest     -> newest pose, alpha 1, bounded extrapolation.
    // Before oldest   -> oldest pose, alpha 0, no extrapolation.
    bool Sample(uint32_t nowMs, T& outA, T& outB, float& outAlpha, float& outExtrapSec) const {
        outAlpha      = 0.0f;
        outExtrapSec  = 0.0f;
        if (count_ == 0) return false;

        const std::size_t oldestIdx = (head_ + Capacity - count_) % Capacity;
        const Entry& oldest = buf_[oldestIdx];
        const Entry& newest = buf_[(head_ + Capacity - 1) % Capacity];
        const uint32_t t    = nowMs - renderDelayMs;

        if (TimeDiffMs(t, oldest.timeMs) <= 0) {
            outA = oldest.value;
            outB = oldest.value;
            return true;
        }
        if (TimeDiffMs(t, newest.timeMs) >= 0) {
            outA     = newest.value;
            outB     = newest.value;
            outAlpha = 1.0f;
            float maxSec = (maxExtrapSec < 0.0f) ? 0.0f : maxExtrapSec;
            outExtrapSec = ClampMs(static_cast<uint32_t>(TimeDiffMs(t, newest.timeMs)),
                                   static_cast<uint32_t>(maxSec * 1000.0f)) * 0.001f;
            return true;
        }

        for (std::size_t i = 0; i + 1 < count_; ++i) {
            const Entry& a = buf_[(oldestIdx + i) % Capacity];
            const Entry& b = buf_[(oldestIdx + i + 1) % Capacity];
            if (TimeDiffMs(t, a.timeMs) >= 0 && TimeDiffMs(t, b.timeMs) <= 0) {
                outA     = a.value;
                outB     = b.value;
                int32_t span = TimeDiffMs(b.timeMs, a.timeMs);
                outAlpha = (span > 0)
                             ? Clamp01(static_cast<float>(TimeDiffMs(t, a.timeMs)) /
                                       static_cast<float>(span))
                             : 1.0f;
                return true;
            }
        }

        // Out-of-order samples: fall back to a oldest->newest blend.
        outA     = oldest.value;
        outB     = newest.value;
        int32_t span = TimeDiffMs(newest.timeMs, oldest.timeMs);
        outAlpha = (span > 0)
                     ? Clamp01(static_cast<float>(TimeDiffMs(t, oldest.timeMs)) /
                               static_cast<float>(span))
                     : 1.0f;
        return true;
    }

private:
    struct Entry {
        T        value{};
        uint32_t timeMs = 0;
    };

    std::array<Entry, Capacity> buf_{};
    std::size_t head_  = 0;
    std::size_t count_ = 0;
};

// True when a pose error beyond `threshold` metres means the remote entity
// teleported (streaming hitch, vehicle swap) and must snap instead of lerp.
inline bool ShouldTeleportSnap(float dx, float dy, float dz, float threshold = 18.0f) {
    float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    return dist > threshold;
}

// ---------------------------------------------------------------------------
// ExplosionDedupeGuard: fixed ring of recent explosions so a relayed
// explosion never echoes back and re-triggers itself.
// ---------------------------------------------------------------------------
class ExplosionDedupeGuard {
public:
    static constexpr std::size_t kCapacity = 16;

    void Clear() {
        count_ = 0;
        head_  = 0;
    }

    void Record(float x, float y, float z, uint32_t nowMs) {
        Entry& e    = buf_[head_];
        e.x         = x;
        e.y         = y;
        e.z         = z;
        e.timeMs    = nowMs;
        head_       = (head_ + 1) % kCapacity;
        if (count_ < kCapacity) ++count_;
    }

    bool IsDuplicate(float x, float y, float z, uint32_t nowMs,
                     float radiusM = 4.5f, uint32_t windowMs = 2000) const {
        const float radiusSq = radiusM * radiusM;
        for (std::size_t i = 0; i < count_; ++i) {
            const Entry& e = buf_[i];
            int32_t age = TimeDiffMs(nowMs, e.timeMs);
            if (age < 0 || static_cast<uint32_t>(age) > windowMs) continue;
            float dx = e.x - x;
            float dy = e.y - y;
            float dz = e.z - z;
            if (dx * dx + dy * dy + dz * dz <= radiusSq) return true;
        }
        return false;
    }

private:
    struct Entry {
        float    x = 0, y = 0, z = 0;
        uint32_t timeMs = 0;
    };

    std::array<Entry, kCapacity> buf_{};
    std::size_t head_  = 0;
    std::size_t count_ = 0;
};

// ---------------------------------------------------------------------------
// WantedSyncGuard: suppresses Host wanted-level writes during cutscenes and
// right after a local/player-driven ClearWanted so stars do not flicker back.
// ---------------------------------------------------------------------------
class WantedSyncGuard {
public:
    void Clear() {
        suppressArmed_   = false;
        suppressUntilMs_ = 0;
    }

    void MarkCleared(uint32_t nowMs, uint32_t suppressMs = 4000) {
        suppressUntilMs_ = nowMs + suppressMs;
        suppressArmed_   = true;
    }

    bool IsInSuppressWindow(uint32_t nowMs) const {
        if (!suppressArmed_) return false;
        return TimeDiffMs(nowMs, suppressUntilMs_) <= 0;
    }

    bool ShouldApplyHostWanted(uint8_t hostWanted, uint8_t localWanted,
                               bool inCutscene, uint32_t nowMs) const {
        if (inCutscene) return false;
        if (hostWanted > 0 && IsInSuppressWindow(nowMs)) return false;
        return hostWanted != localWanted;
    }

private:
    bool     suppressArmed_   = false;
    uint32_t suppressUntilMs_ = 0;
};

// ---------------------------------------------------------------------------
// RadioSyncGuard: driver is authoritative for the shared car radio; a
// passenger's manual tune gets a grace window before remote stations apply.
// ---------------------------------------------------------------------------
class RadioSyncGuard {
public:
    // Valid GTA IV radio station indexes are 0..31; 255 means radio off.
    static bool IsValidStationIndex(uint8_t idx) {
        return idx < 32 || idx == 255;
    }

    void Clear() {
        graceArmed_         = false;
        graceUntilMs_       = 0;
        lastAppliedStation_ = 255;
    }

    void NoteLocalTune(uint8_t station, uint32_t nowMs, uint32_t graceMs = 8000) {
        graceUntilMs_       = nowMs + graceMs;
        graceArmed_         = true;
        lastAppliedStation_ = station;
    }

    void NoteRemoteApplied(uint8_t station) {
        lastAppliedStation_ = station;
    }

    bool IsInGraceWindow(uint32_t nowMs) const {
        if (!graceArmed_) return false;
        return TimeDiffMs(nowMs, graceUntilMs_) <= 0;
    }

    bool ShouldApplyRemoteStation(uint8_t remoteStation, uint8_t localStation,
                                  bool isDriver, uint32_t nowMs) const {
        if (isDriver) return false;
        if (!IsValidStationIndex(remoteStation)) return false;
        if (remoteStation == localStation) return false;
        if (IsInGraceWindow(nowMs)) return false;
        return true;
    }

    uint8_t LastAppliedStation() const { return lastAppliedStation_; }

private:
    bool     graceArmed_         = false;
    uint32_t graceUntilMs_       = 0;
    uint8_t  lastAppliedStation_ = 255;
};

// ---------------------------------------------------------------------------
// EntityPriorityRanker: scores candidate sync entities so the Host always
// streams the vehicles/peds that matter most within the per-batch caps.
// Lower score = higher priority.
// ---------------------------------------------------------------------------
class EntityPriorityRanker {
public:
    struct PlayerAnchor {
        float x = 0, y = 0, z = 0;
    };

    static constexpr float kNoAnchorDist = 1000000.0f;

    static float MinDistToPlayers(float ex, float ey, float ez,
                                  const PlayerAnchor* anchors, std::size_t count) {
        if (anchors == nullptr || count == 0) return kNoAnchorDist;
        float best = kNoAnchorDist;
        for (std::size_t i = 0; i < count; ++i) {
            float dx = anchors[i].x - ex;
            float dy = anchors[i].y - ey;
            float dz = anchors[i].z - ez;
            float d  = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d < best) best = d;
        }
        return best;
    }

    static float ScoreVehicle(float minDist, bool isHostVeh, bool isWingman,
                              bool isMission, bool isOccupied) {
        float score = minDist;
        if (isHostVeh)  score -= 10000.0f;
        if (isWingman)  score -= 5000.0f;
        if (isMission)  score -= 2000.0f;
        if (isOccupied) score -= 500.0f;
        return score;
    }

    static float ScorePed(float minDist, bool inCombat, bool shooting,
                          bool hasWeapon, bool inSyncedVeh) {
        float score = minDist;
        if (inCombat || shooting) score -= 5000.0f;
        if (hasWeapon)            score -= 1500.0f;
        if (inSyncedVeh)          score -= 800.0f;
        return score;
    }
};

// ---------------------------------------------------------------------------
// CollisionAndDamageGuard: small rules that stop common co-op annoyances -
// players shoving each other at close range, bump/ram false vehicle damage,
// and freshly killed peds being snapped upright before the Host relays death.
// ---------------------------------------------------------------------------
class CollisionAndDamageGuard {
public:
    static bool ShouldRelaxRemotePlayerCollision(float distToLocalM,
                                                 bool remoteInVeh, bool localInVeh) {
        return !remoteInVeh && !localInVeh &&
               distToLocalM >= 0.0f && distToLocalM < 1.15f;
    }

    static bool ShouldRelayPartnerVehicleDamage(bool localInVehicle, bool localShooting,
                                                bool localMelee, uint32_t weaponHash) {
        if (localInVehicle) return localShooting;
        return localShooting || localMelee || weaponHash != 0;
    }

    static bool IsWithinLethalBlowGrace(uint32_t lethalHitMs, uint32_t nowMs,
                                        uint32_t graceMs = 600) {
        if (lethalHitMs == 0) return false;
        int32_t age = TimeDiffMs(nowMs, lethalHitMs);
        return age >= 0 && static_cast<uint32_t>(age) <= graceMs;
    }
};

// ---------------------------------------------------------------------------
// CrashThrottlePolicy: throttles repeated crash logging and tracks consecutive
// fault bursts. If a mod tick faults >= burstLimit times in a row, ticks are
// paused for a cooldown window before retrying. Portable: no platform headers,
// wrap-safe 32-bit millisecond timestamps only.
// ---------------------------------------------------------------------------
class CrashThrottlePolicy {
public:
    static constexpr uint32_t kDefaultLogIntervalMs = 2000;
    static constexpr uint32_t kDefaultBurstLimit    = 10;
    static constexpr uint32_t kDefaultCooldownMs    = 5000;

    void Reset() {
        hasLogged_         = false;
        lastLogMs_         = 0;
        consecutiveFaults_ = 0;
        cooldownArmed_     = false;
        cooldownUntilMs_   = 0;
    }

    // True (and records the log) when at least `logIntervalMs` has passed
    // since the last logged fault; the first fault always logs.
    bool AllowLog(uint32_t nowMs, uint32_t logIntervalMs = kDefaultLogIntervalMs) {
        if (hasLogged_ &&
            TimeDiffMs(nowMs, lastLogMs_) < static_cast<int32_t>(logIntervalMs)) {
            return false;
        }
        hasLogged_ = true;
        lastLogMs_ = nowMs;
        return true;
    }

    // Call once per caught fault. After `burstLimit` consecutive faults the
    // tick cooldown engages and the burst counter restarts.
    void NoteFault(uint32_t nowMs, uint32_t burstLimit = kDefaultBurstLimit,
                   uint32_t cooldownMs = kDefaultCooldownMs) {
        ++consecutiveFaults_;
        if (burstLimit > 0 && consecutiveFaults_ >= burstLimit) {
            cooldownArmed_   = true;
            cooldownUntilMs_ = nowMs + cooldownMs;
            consecutiveFaults_ = 0;
        }
    }

    // Call after a clean (fault-free) tick: breaks the consecutive burst.
    void NoteSuccess() {
        consecutiveFaults_ = 0;
    }

    // True while the post-burst cooldown is still running.
    bool IsTickPaused(uint32_t nowMs) const {
        if (!cooldownArmed_) return false;
        return TimeDiffMs(nowMs, cooldownUntilMs_) <= 0;
    }

    uint32_t ConsecutiveFaults() const { return consecutiveFaults_; }

private:
    bool     hasLogged_         = false;
    uint32_t lastLogMs_         = 0;
    uint32_t consecutiveFaults_ = 0;
    bool     cooldownArmed_     = false;
    uint32_t cooldownUntilMs_   = 0;
};

// ---------------------------------------------------------------------------
// VehicleDamageMask: packs 4 main burst tyres (FL, FR, RL, RR -> bits 0..3)
// and 4 main broken/damaged doors (FL, FR, RL, RR -> bits 4..7) into the
// existing 1-byte SyncedVehicleData::reserved slot (zero protocol change).
// ---------------------------------------------------------------------------
struct VehicleDamageMask {
    static constexpr uint32_t kWheelIndices[4] = { 0u, 1u, 4u, 5u };

    static uint8_t Pack(uint8_t tyreBits4, uint8_t doorBits4) {
        return static_cast<uint8_t>((tyreBits4 & 0x0Fu) | ((doorBits4 & 0x0Fu) << 4));
    }

    static uint8_t TyreBits(uint8_t packed) {
        return static_cast<uint8_t>(packed & 0x0Fu);
    }

    static uint8_t DoorBits(uint8_t packed) {
        return static_cast<uint8_t>((packed >> 4) & 0x0Fu);
    }

    static bool IsTyreBurst(uint8_t packed, int idx) {
        if (idx < 0 || idx >= 4) return false;
        return ((packed >> idx) & 1u) != 0;
    }

    static bool IsDoorBroken(uint8_t packed, int idx) {
        if (idx < 0 || idx >= 4) return false;
        return ((packed >> (idx + 4)) & 1u) != 0;
    }
};

// ---------------------------------------------------------------------------
// ScriptObjectSyncPolicy: decides whether a Host script-created object is a
// real world/mission prop worth replicating to Partners (rejects origin/junk
// coords and excessively distant ambient objects).
// ---------------------------------------------------------------------------
struct ScriptObjectSyncPolicy {
    static constexpr float kMaxSyncDistMeters = 260.0f;
    static constexpr float kMoveThresholdMeters = 0.35f;

    static bool ShouldReplicateObject(uint32_t modelHash, float objX, float objY, float objZ,
                                      float hostX, float hostY, float hostZ,
                                      bool inMission) {
        if (modelHash == 0u) return false;
        // Reject origin-placed utility/HUD objects (e.g., phone handsets spawned at 0,0,0)
        if (std::fabs(objX) < 1.0f && std::fabs(objY) < 1.0f && std::fabs(objZ) < 1.0f) {
            return false;
        }
        float dx = objX - hostX;
        float dy = objY - hostY;
        float dz = objZ - hostZ;
        float distSq = dx * dx + dy * dy + dz * dz;
        float maxDist = inMission ? kMaxSyncDistMeters : 85.0f;
        return distSq <= (maxDist * maxDist);
    }

    static bool HasMovedEnough(float oldX, float oldY, float oldZ,
                               float newX, float newY, float newZ) {
        float dx = newX - oldX;
        float dy = newY - oldY;
        float dz = newZ - oldZ;
        return (dx * dx + dy * dy + dz * dz) >= (kMoveThresholdMeters * kMoveThresholdMeters);
    }

    // True when the shortest 360-degree arc between two headings is at least
    // `threshDeg` degrees. Wrap-safe across the 359 -> 0 boundary.
    static bool HasHeadingChangedEnough(float oldDeg, float newDeg, float threshDeg = 4.0f) {
        float d = std::fmod(newDeg - oldDeg, 360.0f);
        if (d < 0.0f) d += 360.0f;  // now in [0, 360)
        if (d > 180.0f) d = 360.0f - d;
        return d >= threshDeg;
    }
};

// ---------------------------------------------------------------------------
// VehicleVisualPolicy: derives purely cosmetic remote-vehicle cues (steering
// wheel angle and brake-light intent) from already-synced motion, so the wire
// format needs no change.
// ---------------------------------------------------------------------------
struct VehicleVisualPolicy {
    static float EstimateSteerBias(float yawRateDegPerSec, float speedMps) {
        if (speedMps < 0.8f) return 0.0f;
        float bias = yawRateDegPerSec / 90.0f;
        return std::max(-0.55f, std::min(0.55f, bias));
    }

    static bool ShouldShowBrakeLights(float prevSpeedMps, float curSpeedMps,
                                      float dtSec, bool hasDriver) {
        if (hasDriver && curSpeedMps < 0.35f) return true;
        if (dtSec > 0.01f && curSpeedMps > 1.2f &&
            ((prevSpeedMps - curSpeedMps) / dtSec) >= 3.5f) {
            return true;
        }
        return false;
    }
};

// ---------------------------------------------------------------------------
// RemoteAnimPolicy: decides when a remote ped may play a smooth enter/exit car
// animation instead of an instant teleport, and when a rising climb edge should
// replay. Keeps remote avatars fluid without ever warping a moving car.
// ---------------------------------------------------------------------------
struct RemoteAnimPolicy {
    static constexpr float    kSmoothEnterMaxDistM = 5.0f;
    static constexpr float    kSmoothCarMaxSpeedMps = 2.0f;
    static constexpr uint32_t kEnterTimeoutMs      = 1800u;
    static constexpr uint32_t kExitTimeoutMs       = 1400u;

    static bool ShouldUseSmoothCarEnter(float pedToCarDistM, float carSpeedMps,
                                        uint32_t animStartMs, uint32_t nowMs) {
        if (!(pedToCarDistM <= kSmoothEnterMaxDistM && carSpeedMps <= kSmoothCarMaxSpeedMps)) {
            return false;
        }
        return animStartMs == 0 ||
               TimeDiffMs(nowMs, animStartMs) < static_cast<int32_t>(kEnterTimeoutMs);
    }

    static bool ShouldUseSmoothCarExit(float carSpeedMps, uint32_t animStartMs, uint32_t nowMs) {
        if (!(carSpeedMps <= kSmoothCarMaxSpeedMps)) return false;
        return animStartMs == 0 ||
               TimeDiffMs(nowMs, animStartMs) < static_cast<int32_t>(kExitTimeoutMs);
    }

    static bool ShouldTriggerClimb(float velZ, float horizSpeed, bool inAir, bool wasClimbing) {
        return !wasClimbing && !inAir && velZ >= 1.3f && horizSpeed <= 2.6f;
    }
};

// ---------------------------------------------------------------------------
// CutsceneStagePolicy: pure rules for the crash-free 8-stage partner cutscene
// state machine (abort preload, choose the post-teardown stage, and the
// wrap-safe Host-flag fallback unlock).
// ---------------------------------------------------------------------------
struct CutsceneStagePolicy {
    static bool ShouldAbortPreloadStage(int stage, bool hostEnded, bool hasQueuedNext) {
        return (stage == 1 || stage == 2 || stage == 3) && hostEnded && !hasQueuedNext;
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
// VehicleDoorOpenPolicy: 6-bit door open mask (0..5 = FL, FR, RL, RR, hood,
// trunk) diffing so the Host only relays doors that actually changed. Portable
// and wire-free: the mask travels inside an existing @SYS:VDO: toast string.
// ---------------------------------------------------------------------------
struct VehicleDoorOpenPolicy {
    static constexpr uint8_t kDoorMask = 0x3Fu; // bits 0..5

    static uint8_t DiffToOpen(uint8_t prevMask, uint8_t curMask) {
        return static_cast<uint8_t>((curMask & static_cast<uint8_t>(~prevMask)) & kDoorMask);
    }

    static uint8_t DiffToShut(uint8_t prevMask, uint8_t curMask) {
        return static_cast<uint8_t>((prevMask & static_cast<uint8_t>(~curMask)) & kDoorMask);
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

// ---------------------------------------------------------------------------
// WeaponPolicy: portable whitelist for weapon ids that can be handed straight
// to GIVE_WEAPON_TO_CHAR / SET_CURRENT_CHAR_WEAPON. GTA IV uses 1..36 for real
// giveable weapons; 0 and 46 (0x2E, unarmed) must never reach the natives.
// ---------------------------------------------------------------------------
inline bool IsValidGiveableWeapon(uint32_t wep) {
    return wep >= 1u && wep <= 36u;
}

// ---------------------------------------------------------------------------
// VehicleWindowPolicy: 4-bit broken-window mask (0..3 = FL, FR, RL, RR) diffing
// so the Host only relays windows that actually shattered. Portable and
// wire-free: the mask travels inside an existing @SYS:VWN: toast string.
// ---------------------------------------------------------------------------
struct VehicleWindowPolicy {
    static constexpr uint32_t kMaxWindowCount = 4;
    static constexpr uint8_t  kAllWindowsMask = 0x0Fu;

    static uint8_t DiffNewlySmashed(uint8_t prevBrokenMask, uint8_t curBrokenMask) {
        return static_cast<uint8_t>((curBrokenMask & kAllWindowsMask) &
                                    static_cast<uint8_t>(~(prevBrokenMask & kAllWindowsMask)));
    }

    static bool ShouldBroadcast(uint8_t prevBrokenMask, uint8_t curBrokenMask) {
        return DiffNewlySmashed(prevBrokenMask, curBrokenMask) != 0;
    }
};

} // namespace policy
} // namespace gciv