#pragma once

// Pure, portable sync policies shared by the server and both client roles.
// No game or platform headers: compiles on Linux g++ and Windows MinGW alike.

#include "conversation_policy.hpp"
#include "remote_roster_policy.hpp"
#include "protocol.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace gciv {
namespace policy {

// A remote ped that is ducking or taking cover should visually duck so it
// hides behind cover instead of standing bolt upright.
// Wrap-safe unsigned 32-bit millisecond timestamp comparison.
// Negative when `a` is before `b`, positive when `a` is after `b`
// (valid for differences below 2^31 ms, i.e. ~24.9 days).
inline int32_t TimeDiffMs(uint32_t a, uint32_t b) {
    return static_cast<int32_t>(a - b);
}

// Keep a tracker per stream and connection so out-of-order datagrams
// cannot undo a more recent state change.
class LatestSequence {
public:
    bool Accept(uint32_t seq) {
        if (seen_ && static_cast<int32_t>(seq - latest_) <= 0) return false;
        latest_ = seq;
        seen_ = true;
        return true;
    }

private:
    uint32_t latest_ = 0;
    bool seen_ = false;
};

// A Welcome completes the handshake even if a newer role packet arrived first.
class HostRoleAuthority {
public:
    bool AcceptRole(uint32_t seq, uint32_t hostPlayerId) {
        if (!sequence_.Accept(seq)) return false;
        if (!hasAuthority_ || hostPlayerId_ != hostPlayerId) hostSinceSequence_ = seq;
        hasAuthority_ = true;
        hostPlayerId_ = hostPlayerId;
        return true;
    }

    void NormalizeWelcome(uint32_t seq, WelcomePayload& welcome) {
        AcceptRole(seq, welcome.hostPlayerId);
        welcome.hostPlayerId = hostPlayerId_;
        welcome.isHost = IsHost(welcome.playerId) ? 1 : 0;
    }

    uint32_t HostPlayerId() const { return hostPlayerId_; }
    uint32_t HostSinceSequence() const { return hostSinceSequence_; }

    bool IsHost(uint32_t playerId) const {
        return playerId != 0 && playerId == hostPlayerId_;
    }

private:
    LatestSequence sequence_;
    uint32_t hostPlayerId_ = 0;
    uint32_t hostSinceSequence_ = 0;
    bool hasAuthority_ = false;
};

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

    // A body that was never sent while alive (shot right after a jump, for example) matters only where a
    // player can see it: it lay at the Host's feet and the Partner's street was empty.
    static constexpr float kFreshBodyM = 35.0f;
    static bool SkipBody(bool dead, bool mission, bool sentBefore, float minDist) {
        return dead && !mission && !sentBefore && minDist > kFreshBodyM;
    }

    // Bodies only use the room that the living leave in a batch.
    static constexpr float kBodyPenalty = 5000.0f;

    static float ScorePed(float minDist, bool inCombat, bool shooting,
                          bool hasWeapon, bool inSyncedVeh, bool isMission = false) {
        float score = minDist;
        if (inCombat || shooting) score -= 5000.0f;
        if (isMission)            score -= 3500.0f;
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
// The middle wheels of a three-axle truck (bits 8, 9) travel above the seat
// count, which nobody reads.
// ---------------------------------------------------------------------------
struct VehicleDamageMask {
    static constexpr int kTyres = 6;
    static constexpr uint32_t kWheelIndices[kTyres] = { 0u, 1u, 4u, 5u, 2u, 3u };
    static constexpr uint16_t kTyreBits[kTyres] = { 1u, 2u, 4u, 8u, 0x100u, 0x200u };
    static constexpr int kSeatBits = 5;

    static constexpr uint8_t kPedals = 0x80u; // the steering angle carries the pedals (VehicleControls)

    static int8_t PackSeats(uint32_t seats, uint16_t mask, bool pedals = false) {
        return static_cast<int8_t>(std::min<uint32_t>(seats, 16u) | ((mask >> 8 & 3u) << kSeatBits) | (pedals ? kPedals : 0u));
    }
    static bool HasPedals(int8_t seats) { return (static_cast<uint8_t>(seats) & kPedals) != 0; }
    static uint16_t Unpack(uint8_t reserved, int8_t seats) {
        return static_cast<uint16_t>(reserved | ((static_cast<uint8_t>(seats) >> kSeatBits & 3u) << 8));
    }

    static uint8_t Pack(uint8_t tyreBits4, uint8_t doorBits4) {
        return static_cast<uint8_t>((tyreBits4 & 0x0Fu) | ((doorBits4 & 0x0Fu) << 4));
    }

    static uint8_t TyreBits(uint8_t packed) {
        return static_cast<uint8_t>(packed & 0x0Fu);
    }

    static uint8_t DoorBits(uint16_t packed) {
        return static_cast<uint8_t>((packed >> 4) & 0x0Fu);
    }

    static bool IsTyreBurst(uint16_t packed, int idx) {
        return idx >= 0 && idx < kTyres && (packed & kTyreBits[idx]) != 0;
    }

    static bool IsDoorBroken(uint16_t packed, int idx) {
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
    static float EstimateSteerBias(float yawRateDegPerSec, float forwardSpeed) {
        // Backing up reverses yaw for the same wheel angle.
        if (std::fabs(forwardSpeed) < 0.8f) return 0.0f;
        float bias = yawRateDegPerSec / (forwardSpeed < 0.f ? -90.f : 90.f);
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

// Keeps the doors of a car copy like the real car's. A copy's own get-in animation can leave a door
// open that is shut on the real car, and a message can miss a car the player sits in: nothing else
// ever corrects that. A door must differ on several checks in a row, so people can get in and out.
struct DoorReconcilePolicy {
    static constexpr uint32_t kCheckMs = 500u;
    static constexpr float kMovingSpeed = 3.0f;
    static constexpr float kOpenRatio = 0.1f;      // the copy's door counts as open from here
    static constexpr float kRealOpenRatio = 0.3f;  // and the real car's, when it is reported
    static constexpr uint8_t kChecksOpen = 2, kChecksShutMoving = 3, kChecksShutParked = 6;
    static constexpr int kDoors = 6;
    // Something holds the copy's door (a wall, another car): it flapped every second for good. After this
    // many corrections it is left alone until the real door changes or the copy agrees for kHolds checks.
    static constexpr uint8_t kTries = 4, kHolds = 10;

    struct Fix { uint8_t open = 0, shut = 0; };

    uint32_t lastCheckMs = 0;
    uint8_t  differs[kDoors]{}, tries[kDoors]{}, holds[kDoors]{};
    uint8_t  lastReal = 0;

    bool Due(uint32_t nowMs) {
        if (nowMs - lastCheckMs < kCheckMs) return false;
        lastCheckMs = nowMs;
        return true;
    }

    // realKnown: the real car's doors are reported (Host's cars). Otherwise doors are only shut, and
    // only while it drives.
    Fix Check(uint8_t copyMask, uint8_t realMask, float speed, bool realKnown) {
        const bool moving = speed >= kMovingSpeed;
        Fix fix;
        for (int d = 0; d < kDoors; ++d) {
            const uint8_t bit = static_cast<uint8_t>(1u << d);
            const bool copyOpen = (copyMask & bit) != 0, realOpen = realKnown && (realMask & bit) != 0;
            if (realOpen != ((lastReal & bit) != 0)) tries[d] = holds[d] = 0;
            if (copyOpen == realOpen || (!realKnown && !moving)) {
                differs[d] = 0;
                if (copyOpen == realOpen && holds[d] < kHolds && ++holds[d] == kHolds) tries[d] = 0;
                continue;
            }
            holds[d] = 0;
            if (tries[d] >= kTries) continue;
            const uint8_t need = realOpen ? kChecksOpen : moving ? kChecksShutMoving : kChecksShutParked;
            if (++differs[d] < need) continue;
            differs[d] = 0;
            ++tries[d];
            (realOpen ? fix.open : fix.shut) |= bit;
        }
        lastReal = realKnown ? realMask : 0;
        return fix;
    }
};

// ---------------------------------------------------------------------------
// WeaponPolicy: portable whitelist for weapon ids that can be handed straight
// to GIVE_DELAYED_WEAPON_TO_CHAR / GIVE_WEAPON_TO_CHAR / SET_CURRENT_CHAR_WEAPON.
// Verified against GTAIV.exe 1.2.0.59 eWeaponType + WeaponInfo.xml across
// GTAIV/TLAD/TBoGT: rejects projectile/unused/turret ids {6,8,19,20,23,25} and
// unarmed/object/vehicle weapons (0, 37+, 46).
// ---------------------------------------------------------------------------
inline bool IsValidGiveableWeapon(uint32_t wep) {
    if (wep < 1u || wep > 36u) return false;
    switch (wep) {
        case 6u:  // ROCKET projectile
        case 8u:  // UNUSED0
        case 19u: // FTHROWER (empty)
        case 20u: // MINIGUN (turret)
        case 23u: // EPISODIC_3 (unused)
        case 25u: // EPISODIC_5 (GL projectile)
            return false;
        default:
            return true;
    }
}

// ---------------------------------------------------------------------------
// WeaponSyncPolicy & WeaponInventoryDiff: Host -> Partner weapon acquisition
// and ammo top-up sync over @SYS:WPN:<weaponId>:<ammo>:<0|1>.
// ---------------------------------------------------------------------------
struct WeaponSyncPolicy {
    static constexpr uint32_t kMinSlot             = 1u;
    static constexpr uint32_t kMaxSlot             = 8u;
    static constexpr uint32_t kSlotCount           = 8u;
    static constexpr uint32_t kMaxSyncAmmo         = 9999u;
    static constexpr uint32_t kAmmoGainMinDelta    = 15u;
    static constexpr uint32_t kLowAmmoGainMinDelta = 1u;

    struct SlotSnapshot {
        uint32_t weaponId = 0;
        uint32_t ammo     = 0;
    };

    struct WeaponGrantMsg {
        uint32_t weaponId = 0;
        uint32_t ammo     = 0;
        bool     notify   = false;
    };

    enum class PartnerWeaponAction : uint8_t {
        None = 0,
        GiveNewWeapon,
        UpgradeAmmoOnly
    };

    static uint32_t SlotForWeapon(uint32_t wep) {
        if (!IsValidGiveableWeapon(wep)) return 0u;
        switch (wep) {
            case 1u: case 2u: case 3u: case 24u:
                return 1u; // MELEE
            case 7u: case 9u: case 27u: case 29u:
                return 2u; // HANDGUN
            case 10u: case 11u: case 22u: case 26u: case 30u: case 31u:
                return 3u; // SHOTGUN
            case 12u: case 13u: case 32u: case 33u:
                return 4u; // SMG
            case 14u: case 15u: case 34u:
                return 5u; // RIFLE
            case 16u: case 17u: case 35u:
                return 6u; // SNIPER
            case 18u: case 21u:
                return 7u; // HEAVY
            case 4u: case 5u: case 28u: case 36u:
                return 8u; // THROWN
            default:
                return 0u;
        }
    }

    static bool IsMeleeWeapon(uint32_t wep) {
        return SlotForWeapon(wep) == 1u;
    }

    static bool IsLowAmmoWeapon(uint32_t wep) {
        uint32_t s = SlotForWeapon(wep);
        return s == 7u || s == 8u;
    }

    static uint32_t ClampAmmo(uint32_t wep, uint32_t ammo) {
        if (!IsValidGiveableWeapon(wep)) return 0u;
        if (IsMeleeWeapon(wep)) return 1u;
        return (ammo > kMaxSyncAmmo) ? kMaxSyncAmmo : ammo;
    }

    static const char* WeaponDisplayName(uint32_t wep) {
        switch (wep) {
            case 1u:  return "Baseball Bat";
            case 2u:  return "Pool Cue";
            case 3u:  return "Knife";
            case 4u:  return "Grenade";
            case 5u:  return "Molotov";
            case 7u:  return "Pistol";
            case 9u:  return "Combat Pistol";
            case 10u: return "Pump Shotgun";
            case 11u: return "Combat Shotgun";
            case 12u: return "Micro SMG";
            case 13u: return "SMG";
            case 14u: return "Assault Rifle";
            case 15u: return "Carbine Rifle";
            case 16u: return "Combat Sniper";
            case 17u: return "Sniper Rifle";
            case 18u: return "RPG";
            case 21u: return "Grenade Launcher";
            case 22u: return "Assault Shotgun";
            case 24u: return "Pool Cue";
            case 26u: return "Sawed-off Shotgun";
            case 27u: return "Automatic 9mm";
            case 28u: return "Pipe Bomb";
            case 29u: return "Pistol .44";
            case 30u: return "Explosive Shotgun";
            case 31u: return "Assault Shotgun";
            case 32u: return "Assault SMG";
            case 33u: return "Gold SMG";
            case 34u: return "Advanced MG";
            case 35u: return "Advanced Sniper";
            case 36u: return "Sticky Bomb";
            default:  return "Weapon";
        }
    }

    static bool FormatSysBody(uint32_t weaponId, uint32_t ammo, bool notify,
                              char* outBuf, size_t outBufSize) {
        if (!outBuf || outBufSize < 16) return false;
        if (!IsValidGiveableWeapon(weaponId)) return false;
        uint32_t clamped = ClampAmmo(weaponId, ammo);
        if (clamped == 0u) return false;
        int n = std::snprintf(outBuf, outBufSize, "WPN:%u:%u:%u",
                              weaponId, clamped, notify ? 1u : 0u);
        return n > 0 && static_cast<size_t>(n) < outBufSize;
    }

    static bool ParseSysBody(const char* sysPayload, WeaponGrantMsg& out) {
        out = WeaponGrantMsg{};
        if (!sysPayload || std::strncmp(sysPayload, "WPN:", 4) != 0) return false;
        const char* p = sysPayload + 4;

        auto parseUint = [&](uint32_t& val, char& delim) -> bool {
            if (*p < '0' || *p > '9') return false;
            uint64_t acc = 0;
            while (*p >= '0' && *p <= '9') {
                acc = acc * 10u + static_cast<uint64_t>(*p - '0');
                if (acc > 0xFFFFFFFFull) return false;
                ++p;
            }
            val = static_cast<uint32_t>(acc);
            delim = *p;
            return true;
        };

        uint32_t wep = 0, ammo = 0, notifyFlag = 1u;
        char d1 = 0, d2 = 0, d3 = 0;
        if (!parseUint(wep, d1) || d1 != ':') return false;
        ++p;
        if (!parseUint(ammo, d2)) return false;
        if (d2 == ':') {
            ++p;
            if (!parseUint(notifyFlag, d3) || d3 != '\0') return false;
            if (notifyFlag > 1u) return false;
        } else if (d2 != '\0') {
            return false;
        }

        if (!IsValidGiveableWeapon(wep)) return false;
        uint32_t clamped = ClampAmmo(wep, ammo);
        if (clamped == 0u) return false;

        out.weaponId = wep;
        out.ammo     = clamped;
        out.notify   = (notifyFlag != 0u);
        return true;
    }

    static PartnerWeaponAction DecidePartnerApply(uint32_t weaponId, uint32_t hostAmmo,
                                                  bool partnerHasWeapon,
                                                  uint32_t partnerSlotWeapon,
                                                  uint32_t partnerAmmo,
                                                  bool allowReplaceDifferentInSlot,
                                                  uint32_t& outTargetAmmo) {
        outTargetAmmo = 0u;
        if (!IsValidGiveableWeapon(weaponId)) return PartnerWeaponAction::None;
        uint32_t clamped = ClampAmmo(weaponId, hostAmmo);
        if (clamped == 0u) return PartnerWeaponAction::None;

        if (partnerHasWeapon) {
            if (IsMeleeWeapon(weaponId)) return PartnerWeaponAction::None;
            if (clamped > partnerAmmo) {
                outTargetAmmo = clamped;
                return PartnerWeaponAction::UpgradeAmmoOnly;
            }
            return PartnerWeaponAction::None;
        }

        if (!allowReplaceDifferentInSlot &&
            partnerSlotWeapon != 0u &&
            partnerSlotWeapon != weaponId) {
            return PartnerWeaponAction::None;
        }
        outTargetAmmo = clamped;
        return PartnerWeaponAction::GiveNewWeapon;
    }
};

class WeaponInventoryDiff {
public:
    void Reset() {
        baselineReady_ = false;
        for (uint32_t i = 0; i < WeaponSyncPolicy::kSlotCount; ++i) {
            prev_[i] = WeaponSyncPolicy::SlotSnapshot{};
        }
    }

    bool IsBaselineReady() const { return baselineReady_; }

    size_t UpdateAndDiff(const WeaponSyncPolicy::SlotSnapshot cur[WeaponSyncPolicy::kSlotCount],
                         bool hostValidForPoll,
                         WeaponSyncPolicy::WeaponGrantMsg outEvents[WeaponSyncPolicy::kSlotCount]) {
        if (!hostValidForPoll) return 0u;

        WeaponSyncPolicy::SlotSnapshot clean[WeaponSyncPolicy::kSlotCount]{};
        for (uint32_t i = 0; i < WeaponSyncPolicy::kSlotCount; ++i) {
            if (IsValidGiveableWeapon(cur[i].weaponId)) {
                uint32_t cAmmo = WeaponSyncPolicy::ClampAmmo(cur[i].weaponId, cur[i].ammo);
                if (cAmmo > 0u) {
                    clean[i].weaponId = cur[i].weaponId;
                    clean[i].ammo     = cAmmo;
                }
            }
        }

        if (!baselineReady_) {
            for (uint32_t i = 0; i < WeaponSyncPolicy::kSlotCount; ++i) prev_[i] = clean[i];
            baselineReady_ = true;
            return 0u;
        }

        size_t emitted = 0u;
        for (uint32_t i = 0; i < WeaponSyncPolicy::kSlotCount; ++i) {
            uint32_t prevW = prev_[i].weaponId;
            uint32_t prevA = prev_[i].ammo;
            uint32_t curW  = clean[i].weaponId;
            uint32_t curA  = clean[i].ammo;

            if (curW == 0u) {
                prev_[i] = clean[i];
                continue;
            }

            if (curW != prevW) {
                prev_[i] = clean[i];
                outEvents[emitted++] = {curW, curA, true};
                continue;
            }

            // Same weapon in slot: check monotonic ammo increase
            if (!WeaponSyncPolicy::IsMeleeWeapon(curW) && curA > prevA) {
                uint32_t minDelta = WeaponSyncPolicy::IsLowAmmoWeapon(curW)
                    ? WeaponSyncPolicy::kLowAmmoGainMinDelta
                    : WeaponSyncPolicy::kAmmoGainMinDelta;
                if ((curA - prevA) >= minDelta) {
                    prev_[i] = clean[i];
                    outEvents[emitted++] = {curW, curA, false};
                }
            } else if (curA < prevA) {
                prev_[i] = clean[i];
            }
        }
        return emitted;
    }

private:
    bool baselineReady_ = false;
    WeaponSyncPolicy::SlotSnapshot prev_[WeaponSyncPolicy::kSlotCount]{};
};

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

// ---------------------------------------------------------------------------
// PedVerticalSyncPolicy: GTA IV CreateChar / SetCharCoordinates /
// WarpCharFromCarToCoord all add +1.0f to Z (expecting feet Z), whereas
// GetCharCoordinates returns waist/center Z. Also guards deferred vehicle-ped
// spawns, vertical drift snaps, and post-spawn physics wake timing.
// ---------------------------------------------------------------------------
struct PedVerticalSyncPolicy {
    static constexpr float    kCenterToFeetOffsetM    = 1.0f;
    static constexpr float    kGroundProbeSentinelZ   = -100.0f;
    static constexpr float    kMinSafeFeetZ           = -99.0f;
    static constexpr float    kAliveCloseDzThreshM    = 1.25f;
    static constexpr float    kAliveCloseHorizM       = 2.5f;
    static constexpr float    kAliveSlopeFactor       = 0.25f;
    static constexpr float    kAliveMaxDzThreshM      = 3.0f;
    static constexpr float    kDeadOrRagdollDzThreshM = 3.5f;
    static constexpr uint32_t kVerticalSnapCooldownMs = 750u;
    static constexpr uint32_t kPhysicsWakeDelayMs     = 150u;

    static float CenterZToFeetZ(float centerZ) {
        if (!WireSanitizer::IsFinite(centerZ)) return centerZ;
        float feetZ = centerZ - kCenterToFeetOffsetM;
        if (centerZ > kGroundProbeSentinelZ && feetZ <= kGroundProbeSentinelZ) {
            return kMinSafeFeetZ;
        }
        return feetZ;
    }

    static bool ShouldDeferVehiclePedSpawn(bool hasInVehicleFlag, uint32_t vehNetId, bool localVehExists) {
        return hasInVehicleFlag && vehNetId != 0u && !localVehExists;
    }

    static bool ShouldSnapVerticalDrift(float curZ, float targetZ, float horizDistM,
                                        bool isDead, bool isRagdoll, bool inHitReact) {
        if (!WireSanitizer::IsFinite(curZ) || !WireSanitizer::IsFinite(targetZ) ||
            !WireSanitizer::IsFinite(horizDistM)) {
            return false;
        }
        float dz = std::fabs(curZ - targetZ);
        if (isDead || isRagdoll || inHitReact) {
            return dz >= kDeadOrRagdollDzThreshM;
        }
        float thresh = kAliveCloseDzThreshM;
        if (horizDistM > kAliveCloseHorizM) {
            thresh = std::min(kAliveMaxDzThreshM,
                              kAliveCloseDzThreshM + (horizDistM - kAliveCloseHorizM) * kAliveSlopeFactor);
        }
        return dz >= thresh;
    }

    static bool CanApplyVerticalSnap(uint32_t lastSnapMs, uint32_t nowMs,
                                     uint32_t cooldownMs = kVerticalSnapCooldownMs) {
        if (lastSnapMs == 0u) return true;
        return TimeDiffMs(nowMs, lastSnapMs) >= static_cast<int32_t>(cooldownMs);
    }

    static bool ShouldWakeSpawnPhysics(uint32_t spawnMs, bool physicsWoken, uint32_t nowMs) {
        if (physicsWoken || spawnMs == 0u) return false;
        return TimeDiffMs(nowMs, spawnMs) >= static_cast<int32_t>(kPhysicsWakeDelayMs);
    }
};

// ---------------------------------------------------------------------------
// BlipColourPolicy: invert GTA IV's GET_BLIP_COLOUR HUD_COLOUR output
// (0x00904FD0 in 1.2.0.59) back to the BLIP_COLOUR enum expected by
// CHANGE_BLIP_COLOUR (0x009085F0), fixing the +20 color shift on Partner.
// ---------------------------------------------------------------------------
class BlipColourPolicy {
public:
    static uint8_t HudColourToBlipColour(int32_t hudCol) {
        if (hudCol >= 26 && hudCol <= 57) return static_cast<uint8_t>(hudCol - 20);
        switch (hudCol) {
            case 0:  return 0;  // White
            case 1:  return 4;  // Dim White2
            case 3:  return 4;  // White2
            case 4:  return 1;  // Red
            case 5:  return 1;  // Dim Red
            case 6:  return 49; // HUD 6
            case 7:  return 50; // HUD 7
            case 8:  return 3;  // Dim Blue
            case 9:  return 3;  // Blue
            case 10: return 5;  // Yellow
            case 11: return 43; // HUD 11
            case 16: return 2;  // Dim Green
            case 18: return 2;  // Green
            case 58: return 55; // HUD 58
            case 62: return 54; // HUD 62
            default: return (hudCol >= 0 && hudCol <= 55) ? static_cast<uint8_t>(hudCol) : 0u;
        }
    }
};

// ---------------------------------------------------------------------------
// WardrobeCodec: compact 44-hex-char encoder/decoder for the 11 ped drawable +
// 11 texture indices so Host's protagonist outfit travels inside @SYS:HWRD:
// (54 bytes total, fits inside CoopCmdPayload::text[64] with zero wire change).
// ---------------------------------------------------------------------------
struct WardrobeCodec {
    static constexpr size_t kCompCount = 11;
    static constexpr size_t kHexLen    = kCompCount * 4; // 22 bytes -> 44 hex chars

    static void EncodeHex(const uint8_t draw[kCompCount], const uint8_t tex[kCompCount],
                          char outHex[kHexLen + 1]) {
        static constexpr char kHex[] = "0123456789ABCDEF";
        size_t pos = 0;
        for (size_t i = 0; i < kCompCount; ++i) {
            outHex[pos++] = kHex[(draw[i] >> 4) & 0x0Fu];
            outHex[pos++] = kHex[draw[i] & 0x0Fu];
            outHex[pos++] = kHex[(tex[i] >> 4) & 0x0Fu];
            outHex[pos++] = kHex[tex[i] & 0x0Fu];
        }
        outHex[pos] = '\0';
    }

    static int HexVal(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        return -1;
    }

    static bool DecodeHex(const char* hex, uint8_t draw[kCompCount], uint8_t tex[kCompCount]) {
        if (!hex) return false;
        for (size_t i = 0; i < kHexLen; ++i) {
            if (HexVal(hex[i]) < 0) return false;
        }
        for (size_t i = 0; i < kCompCount; ++i) {
            size_t base = i * 4;
            draw[i] = static_cast<uint8_t>((HexVal(hex[base]) << 4) | HexVal(hex[base + 1]));
            tex[i]  = static_cast<uint8_t>((HexVal(hex[base + 2]) << 4) | HexVal(hex[base + 3]));
        }
        return true;
    }
};

// ---------------------------------------------------------------------------
// VehicleWheelDrivePolicy: decides when a moving synced vehicle can be driven
// by GTA IV's own physics (SetCarForwardSpeed + steer bias) instead of the
// per-frame SetCarCoordinatesNoOffset, which resets wheel angular integration
// and makes the tyres look frozen/rolled-in-place. Portable pure math on the
// vehicle's horizontal forward vector and the error toward the target pose.
//
// GTA IV is right-handed Z-up with +Y forward (CCW yaw around +Z: 0 = North/+Y,
// 90 = West/-X). For a quaternion (qx,qy,qz,qw) the right-handed +Y column
// q * (0,1,0) * q^-1 is fwdX = 2*(qx*qy - qw*qz), fwdY = 1 - 2*(qx*qx + qz*qz),
// which reduces to (-sin h, cos h) for a pure CCW yaw h and matches GetCarHeading.
// ---------------------------------------------------------------------------
struct VehicleWheelDrivePolicy {
    // Extract normalized horizontal forward vector (XY projection of q * (0,1,0) * q^-1).
    static void QuatForwardXY(float qx, float qy, float qz, float qw,
                              float& outFwdX, float& outFwdY) {
        float fx = 2.0f * (qx * qy - qw * qz);
        float fy = 1.0f - 2.0f * (qx * qx + qz * qz);
        float len = std::sqrt(fx * fx + fy * fy);
        if (len < 1e-5f) {
            outFwdX = 0.0f;
            outFwdY = 0.0f;
            return;
        }
        outFwdX = fx / len;
        outFwdY = fy / len;
    }

    // Project the position error (dx, dy) onto the vehicle's nose direction.
    // outAlongErr = signed component toward/away from the target along the nose
    // (dot product); outLatErr = signed sideways offset (2D cross product).
    static void ComputeForwardAndLateralError(float fwdX, float fwdY, float dx, float dy,
                                              float& outAlongErr, float& outLatErr) {
        float len = std::sqrt(fwdX * fwdX + fwdY * fwdY);
        if (len < 1e-5f) {
            outAlongErr = 0.0f;
            outLatErr   = 0.0f;
            return;
        }
        float nx = fwdX / len;
        float ny = fwdY / len;
        outAlongErr = nx * dx + ny * dy; // dot
        outLatErr   = nx * dy - ny * dx; // 2D cross
    }

    // Vertical error below this is left to the suspension: writing the driver's
    // centre Z into a car resting on its own springs holds it above the road
    // (or presses it in) and every write resets tyre contact, leaving skid marks.
    static constexpr float kZSnap = 1.5f;

    static bool NeedsGroundSnap(float currentZ, float targetZ) {
        return std::fabs(targetZ - currentZ) >= kZSnap;
    }

    // The speed and rotation written every frame cancel gravity, so a replica that left the road
    // (kerb, slope, bump) stayed up there, up to kZSnap high, for the rest of the drive. While its
    // wheels are off the road there is no tyre contact to protect: lower (or lift) it to the
    // driver's height until the suspension takes over again.
    static constexpr float kFloatM    = 0.05f;
    static constexpr float kFloatRate = 12.0f; // per second, exponential

    static bool NeedsFloatFix(float currentZ, float targetZ, bool onWheels) {
        return !onWheels && std::fabs(targetZ - currentZ) > kFloatM;
    }

    // Z to hand to a coordinate write that only means to correct X/Y.
    static float ReplicaZ(float currentZ, float targetZ, bool onWheels, float dt) {
        if (NeedsGroundSnap(currentZ, targetZ)) return targetZ;
        if (!NeedsFloatFix(currentZ, targetZ, onWheels)) return currentZ;
        return currentZ + (targetZ - currentZ) * (1.0f - std::exp(-kFloatRate * std::max(dt, 0.0f)));
    }

    // Rolling in either direction keeps the wheels spinning. During a slide
    // a scalar speed along the nose cannot reproduce the lateral velocity.
    static bool ShouldUseVelocityDrive(float horizSpeed, float fwdDotVel,
                                       float dist, float latErr, float absDz, bool correcting = false) {
        // During a skid the nose can point along the road while the car moves
        // across it. Finish correcting the slide before resuming wheel drive.
        const float alignment = correcting ? 0.995f : 0.98f;
        const float lateralLimit = correcting ? 0.25f : 0.55f;
        return horizSpeed >= 0.8f && std::fabs(fwdDotVel) >= std::max(0.8f, horizSpeed * alignment) &&
               dist < 2.6f && std::fabs(latErr) < lateralLimit && absDz < kZSnap;
    }

    // Project the correction along travel, then restore the gear's sign.
    static float ComputeCorrectedForwardSpeed(float fwdSpeed, float alongErr) {
        const float direction = fwdSpeed < 0.f ? -1.f : 1.f;
        const float floor = std::fabs(fwdSpeed) >= 0.8f ? 0.2f : 0.f;
        const float magnitude = std::fabs(fwdSpeed) + direction * alongErr * 3.f;
        return direction * std::clamp(magnitude, floor, 55.f);
    }
};

// ---------------------------------------------------------------------------
// DriverSeatArbitrationPolicy: resolves simultaneous driver-seat entry on the
// same synced vehicle so Host and Partner never diverge into two copies.
// Invariant: whenever Host's fresh PlayerState reports PF_IN_VEHICLE with
// vehNetId == netId and seatIndex < 0, Host is the sole authoritative driver.
// ---------------------------------------------------------------------------
struct DriverSeatArbitrationPolicy {
    static constexpr uint32_t kPartnerOriginBit      = 0x80000000u;
    static constexpr uint32_t kHostStateFreshMs      = 2500u;
    static constexpr uint32_t kYieldActionCooldownMs = 400u;
    static constexpr uint32_t kYieldToastCooldownMs  = 3000u;

    enum class PartnerDriverAction : uint8_t {
        AllowLocalDrive  = 0,
        YieldToPassenger = 1,
    };

    static bool IsPartnerOriginatedNetId(uint32_t netId) {
        return (netId & kPartnerOriginBit) != 0u;
    }

    static bool IsHostAuthoritativeDriver(uint32_t vehNetId,
                                          bool hasHostState,
                                          bool hostInVehicle,
                                          uint32_t hostVehNetId,
                                          int8_t hostSeatIndex,
                                          uint32_t hostLastStateMs,
                                          uint32_t nowMs,
                                          uint32_t maxAgeMs = kHostStateFreshMs) {
        if (vehNetId == 0u || !hasHostState || !hostInVehicle) return false;
        if (hostVehNetId != vehNetId || hostSeatIndex != -1) return false;
        int32_t age = TimeDiffMs(nowMs, hostLastStateMs);
        return age >= 0 && static_cast<uint32_t>(age) <= maxAgeMs;
    }

    static PartnerDriverAction EvaluatePartnerInDriverSeat(uint32_t vehNetId,
                                                           bool hasHostState,
                                                           bool hostInVehicle,
                                                           uint32_t hostVehNetId,
                                                           int8_t hostSeatIndex,
                                                           uint32_t hostLastStateMs,
                                                           uint32_t nowMs) {
        return IsHostAuthoritativeDriver(vehNetId, hasHostState, hostInVehicle,
                                         hostVehNetId, hostSeatIndex, hostLastStateMs, nowMs)
                   ? PartnerDriverAction::YieldToPassenger
                   : PartnerDriverAction::AllowLocalDrive;
    }

    static bool ShouldPartnerReleaseKinematicsOnEnter(bool isHost,
                                                      bool localIsUsingThisVeh,
                                                      bool localAlreadyInThisVeh,
                                                      bool driverIsRemotePlayerPed,
                                                      bool hostIsAuthoritativeDriver) {
        if (isHost) return false;
        if (!localIsUsingThisVeh || localAlreadyInThisVeh) return false;
        if (driverIsRemotePlayerPed || hostIsAuthoritativeDriver) return false;
        return true;
    }

    static bool ShouldPartnerSendVehicleUpdate(uint32_t vehNetId,
                                               bool localIsDriver,
                                               bool hostIsAuthoritativeDriver) {
        if (!localIsDriver) return false;
        if (vehNetId != 0u && hostIsAuthoritativeDriver) return false;
        return true;
    }

    static bool ShouldHostAcceptPartnerVehicleUpdate(bool hostVehExistsLocally,
                                                     bool hostLocalPedIsDriver) {
        return !(hostVehExistsLocally && hostLocalPedIsDriver);
    }

    static bool CanRemotePedEnterDriverSeat(bool localPedIsDriver) {
        return !localPedIsDriver;
    }

    static bool CooldownElapsed(uint32_t lastMs, uint32_t nowMs, uint32_t cooldownMs) {
        if (lastMs == 0u) return true;
        return TimeDiffMs(nowMs, lastMs) >= static_cast<int32_t>(cooldownMs);
    }
};

struct HotReloadRidePolicy {
    static constexpr uint32_t kFirstHostNetId = 100u;

    static bool IsHostNetId(uint32_t netId) {
        return netId >= kFirstHostNetId && !DriverSeatArbitrationPolicy::IsPartnerOriginatedNetId(netId);
    }

    static bool CanRestoreHostRide(bool wasHost, bool isHost, bool stillOccupied,
                                   uint32_t savedModel, uint32_t currentModel) {
        return wasHost && isHost && stillOccupied && savedModel != 0 && savedModel == currentModel;
    }

    static bool CanReserveHostRideNetId(uint32_t netId, bool collides) {
        return IsHostNetId(netId) && !collides;
    }

    static uint32_t NextHostNetIdAfterReload(uint32_t current, uint32_t savedNext, uint32_t savedRide) {
        if (IsHostNetId(savedNext)) current = std::max(current, savedNext);
        if (IsHostNetId(savedRide) && IsHostNetId(savedRide + 1u)) {
            current = std::max(current, savedRide + 1u);
        }
        return current;
    }
};

struct RideRoleHandoffPolicy {
    static bool CanPreserveRide(uint32_t candidateNetId, uint32_t currentNetId,
                                int32_t occupiedHandle, int32_t candidateMappedHandle) {
        return candidateNetId != 0 && occupiedHandle != 0 &&
               (currentNetId == 0 || currentNetId == candidateNetId) &&
               (candidateMappedHandle == 0 || candidateMappedHandle == occupiedHandle);
    }

    static bool WasSharedWithNewHost(uint32_t localNetId, uint32_t peerNetId,
                                     uint32_t peerStateMs, uint32_t nowMs) {
        return localNetId != 0 && localNetId == peerNetId &&
               (nowMs - peerStateMs) <= DriverSeatArbitrationPolicy::kHostStateFreshMs;
    }
};

// Pure lifecycle policy for partnerVehicles_ entries on Host and Partner.
// Prevents a stale Partner override from staying trapped by protectLocal on Host
// and snapping Host's car backward when Host steps out, while also ensuring
// Partner never deletes or snaps back a locally protected car.
struct VehicleOverrideLifecyclePolicy {
    enum class ExpiryAction : uint8_t {
        KeepAndDriveKinematics = 0, // Fresh entry: run normal kinematics
        DeleteAndErase,             // Expired & not locally protected: DeleteCar + erase
        ReleaseHostOverrideOnly,    // Host: drop partnerVehicles_ override without DeleteCar
        KeepProtectedNoKinematics,  // Partner: keep vehicle alive while protectLocal, no stale kinematics
    };

    static uint32_t ExpiryMs(bool isHost, bool isPartnerOrigin, float distToLocal, bool isImportantVeh) {
        if (isHost && !isPartnerOrigin) return 1500u; // Partner sends 20Hz only while actively driving
        if (distToLocal < 22.0f) return 12000u;
        return isImportantVeh ? 5000u : 3500u;
    }

    static ExpiryAction DecideExpiry(bool isHost, bool isPartnerOrigin,
                                     bool staleExpired, bool tooFarPartner,
                                     bool protectLocal) {
        if (!staleExpired && !tooFarPartner) return ExpiryAction::KeepAndDriveKinematics;
        if (isHost) {
            if (!isPartnerOrigin || protectLocal) return ExpiryAction::ReleaseHostOverrideOnly;
            return ExpiryAction::DeleteAndErase;
        }
        if (protectLocal) {
            return staleExpired ? ExpiryAction::KeepProtectedNoKinematics
                                : ExpiryAction::KeepAndDriveKinematics;
        }
        return ExpiryAction::DeleteAndErase;
    }
};

// Enforces 1-occupant-per-(vehNetId, seatIndex), stable Host netId reuse across
// GTA IV's 70-95m ambient driver churn, strict in-car verification on Partner
// (never stranding NPF_IN_VEHICLE peds in the street), and aligned vehicle-ped expiry.
struct VehiclePedSeatPolicy {
    static constexpr uint32_t kHostSeatReuseStaleMs      = 10000u;
    static constexpr uint32_t kPartnerAmbientVehExpiryMs = 2500u;
    static constexpr uint32_t kPartnerAmbientFootCloseMs = 4500u;
    static constexpr uint32_t kPartnerAmbientFootFarMs   = 3500u;
    static constexpr uint32_t kPartnerHighPrioCloseMs    = 12000u;
    static constexpr uint32_t kPartnerHighPrioFarMs      = 6000u;
    static constexpr uint32_t kPartnerUnspawnedExpiryMs  = 1500u;
    static constexpr uint32_t kPartnerDeadHighPoolMs     = 1500u;
    static constexpr uint32_t kPartnerDeadNormalMs       = 7000u;
    static constexpr uint32_t kWarpFailBackoffMs         = 1000u;

    enum class PartnerVehiclePedAction : uint8_t {
        NotVehiclePed = 0,
        KeepInVehicle,
        AttemptWarp,
        DeleteAndDefer,
    };

    static bool IsValidVehicleSeat(uint32_t vehNetId, int8_t seatIndex) {
        return vehNetId != 0u && seatIndex >= -1 && seatIndex < 8;
    }

    static uint64_t MakeSeatKey(uint32_t vehNetId, int8_t seatIndex) {
        if (!IsValidVehicleSeat(vehNetId, seatIndex)) return 0ull;
        return (static_cast<uint64_t>(vehNetId) << 8) |
               static_cast<uint64_t>(static_cast<uint8_t>(seatIndex + 1));
    }

    static bool ShouldHostReuseSeatNetId(bool isMissionPed, uint32_t vehNetId, int8_t seatIndex,
                                         uint32_t prevSeatNetId, bool prevNetIdStillAlive) {
        if (isMissionPed || prevSeatNetId == 0u || prevNetIdStillAlive) return false;
        return IsValidVehicleSeat(vehNetId, seatIndex);
    }

    static bool ShouldCandidateReplaceSeatWinner(uint32_t candLastRecvMs, bool candHighPrio, uint32_t candNetId,
                                                 uint32_t winLastRecvMs, bool winHighPrio, uint32_t winNetId) {
        int32_t dt = TimeDiffMs(candLastRecvMs, winLastRecvMs);
        if (dt != 0) return dt > 0;
        if (candHighPrio != winHighPrio) return candHighPrio;
        return candNetId > winNetId;
    }

    static PartnerVehiclePedAction DecidePartnerVehiclePedAction(bool wantInVeh,
                                                                 bool localVehExists,
                                                                 bool pedInTargetVeh,
                                                                 bool seatBlockedByHuman) {
        if (!wantInVeh) return PartnerVehiclePedAction::NotVehiclePed;
        if (!localVehExists || seatBlockedByHuman) return PartnerVehiclePedAction::DeleteAndDefer;
        return pedInTargetVeh ? PartnerVehiclePedAction::KeepInVehicle
                              : PartnerVehiclePedAction::AttemptWarp;
    }

    static uint32_t PartnerPedExpiryMs(bool isSpawnedOrStreaming, bool isDeadPed,
                                       bool isHighPrio, bool inVehicle,
                                       float distToLocalM, size_t totalPedPool) {
        if (!isSpawnedOrStreaming) return kPartnerUnspawnedExpiryMs;
        if (isDeadPed) return (totalPedPool >= 50u) ? kPartnerDeadHighPoolMs : kPartnerDeadNormalMs;
        if (isHighPrio) return (distToLocalM < 24.0f) ? kPartnerHighPrioCloseMs : kPartnerHighPrioFarMs;
        if (inVehicle)  return kPartnerAmbientVehExpiryMs;
        return (distToLocalM < 24.0f) ? kPartnerAmbientFootCloseMs : kPartnerAmbientFootFarMs;
    }
};

// Redirects normal Enter Vehicle (F / Enter / Controller Y, INPUT_ENTER=3) into a free
// passenger seat when beside a teammate-driven vehicle (remote drivers have
// SetCharCantBeDraggedOut + friendly relationship so GTA IV aborts normal entry).
struct PassengerEntryPolicy {
    static constexpr float    kAutoPassengerMaxDistM   = 6.5f;
    static constexpr float    kTeammateTieMarginM      = 0.75f;
    static constexpr float    kWarpAboveSpeedMps       = 3.5f;
    static constexpr uint32_t kSnapDoubleTapWindowMs   = 2500u;
    static constexpr uint32_t kSyncedPedReserveFreshMs = 2500u;

    static bool IsTeammateVehicleBestEnterTarget(float distToTeamM, float distToOtherM) {
        if (!WireSanitizer::IsFinite(distToTeamM) || distToTeamM < 0.0f || distToTeamM > kAutoPassengerMaxDistM)
            return false;
        if (!WireSanitizer::IsFinite(distToOtherM) || distToOtherM < 0.0f) return true;
        return distToTeamM <= (distToOtherM + kTeammateTieMarginM);
    }

    static bool ShouldRedirectEnterToPassenger(bool connected, bool inVeh, bool ctrlOn,
                                               bool menuOpen, bool enterJustPressed,
                                               bool teamVehBest, bool hasFreeSeat) {
        return connected && !inVeh && ctrlOn && !menuOpen && enterJustPressed && teamVehBest && hasFreeSeat;
    }

    static bool ShouldWarpIntoPassengerSeat(bool sameVeh, uint32_t lastMs, uint32_t nowMs, float speedMps) {
        if (WireSanitizer::IsFinite(speedMps) && speedMps > kWarpAboveSpeedMps) return true;
        if (!sameVeh || lastMs == 0u) return false;
        int32_t dt = TimeDiffMs(nowMs, lastMs);
        return dt >= 0 && static_cast<uint32_t>(dt) < kSnapDoubleTapWindowMs;
    }

    static bool IsSyncedPedReservingSeat(bool inVehFlag, bool isDead, uint32_t pedVehNetId, int8_t pedSeat,
                                         uint32_t targetVehNetId, uint32_t targetSeat,
                                         uint32_t lastRecvMs, uint32_t nowMs,
                                         bool isMissionPed, bool localHandleInVeh) {
        if (targetVehNetId == 0u || !inVehFlag || isDead || pedVehNetId != targetVehNetId) return false;
        if (pedSeat != static_cast<int8_t>(targetSeat) || lastRecvMs == 0u) return false;
        int32_t age = TimeDiffMs(nowMs, lastRecvMs);
        if (age < 0 || static_cast<uint32_t>(age) > kSyncedPedReserveFreshMs) return false;
        return isMissionPed || localHandleInVeh;
    }

    static int ChooseSafePassengerSeat(uint32_t maxPassengers, uint32_t openSeatMask,
                                       bool inMission, bool frontReserved, int requestedSeat = -1) {
        uint32_t limit = (maxPassengers > 8u) ? 8u : maxPassengers;
        if (limit == 0u) return -1;
        auto isOpen = [&](uint32_t s) { return s < limit && ((openSeatMask & (1u << s)) != 0u); };
        if (requestedSeat >= 0 && isOpen(static_cast<uint32_t>(requestedSeat))) return requestedSeat;
        if ((inMission || frontReserved) && limit >= 2u) {
            if (limit >= 3u && isOpen(2u)) return 2; // passenger-side rear-right first
            if (isOpen(1u)) return 1;
            for (uint32_t s = 3u; s < limit; ++s) { if (isOpen(s)) return static_cast<int>(s); }
        }
        for (uint32_t s = 0u; s < limit; ++s) { if (isOpen(s)) return static_cast<int>(s); }
        return -1;
    }
};

// Pure portable aiming/shooting task state machine (on-foot + drive-by).
// Eliminates per-frame/short-interval CTaskComplexGun restarts and enforces
// shootMode=5 (GTAIV.exe 0xD4B6E0: continuous fire, zero 2s pre-fire delay).
struct AimShootAnimPolicy {
    enum class Mode : uint8_t { Idle = 0, Aim = 1, Shoot = 2, DriveByAim = 3, DriveByShoot = 4 };
    enum class Action : uint8_t { Keep = 0, IssueAim, IssueShoot, IssueDriveByAim, IssueDriveByShoot, ClearToIdle };
    static constexpr uint32_t kAimDurationMs       = 2500u;
    static constexpr uint32_t kShootDurationMs     = 2200u;
    static constexpr uint32_t kAimRefreshMs        = 1750u;
    static constexpr uint32_t kShootRefreshMs      = 1550u;
    static constexpr uint32_t kAimTurnThrottleMs   = 500u;
    static constexpr uint32_t kShootTurnThrottleMs = 600u;
    static constexpr uint32_t kDriveByRefreshMs    = 850u;
    static constexpr uint32_t kShotLatchMs         = 320u;
    static constexpr uint32_t kShootModeFullAuto   = 5u;
    static constexpr uint32_t kDriveByFireRateShot = 100u;
    static constexpr uint32_t kDriveByFireRateAim  = 1u; // GTAIV 0xC5FCE5 divides 100.0f/rate (never 0!)
    static constexpr float    kAimTurnDegThresh    = 14.0f;
    static constexpr float    kDegToRad            = 0.017453292519943295f;

    static bool IsRangedFirearm(uint32_t wep) {
        uint32_t slot = WeaponSyncPolicy::SlotForWeapon(wep);
        return slot >= 2u && slot <= 7u;
    }
    static bool IsDriveByWeapon(uint32_t wep) {
        uint32_t slot = WeaponSyncPolicy::SlotForWeapon(wep);
        return slot == 2u || slot == 4u || wep == 26u;
    }
    static bool IsShotLatched(uint32_t lastShotMs, uint32_t nowMs, uint32_t latchMs = kShotLatchMs) {
        if (lastShotMs == 0u) return false;
        int32_t dt = TimeDiffMs(nowMs, lastShotMs);
        return dt >= 0 && dt < static_cast<int32_t>(latchMs);
    }
    static Mode DesiredMode(bool inVehicle, bool aiming, bool shooting, uint32_t wep) {
        if (inVehicle) {
            if (!IsDriveByWeapon(wep)) return Mode::Idle;
            return shooting ? Mode::DriveByShoot : (aiming ? Mode::DriveByAim : Mode::Idle);
        }
        if (!IsRangedFirearm(wep)) return Mode::Idle;
        return shooting ? Mode::Shoot : (aiming ? Mode::Aim : Mode::Idle);
    }
    static bool AimDirectionShifted(float pedX, float pedY, float pedZ,
                                    float prevX, float prevY, float prevZ,
                                    float curX, float curY, float curZ,
                                    float degThresh = kAimTurnDegThresh) {
        float ax = prevX - pedX, ay = prevY - pedY, az = prevZ - pedZ;
        float bx = curX - pedX,  by = curY - pedY,  bz = curZ - pedZ;
        float la = std::sqrt(ax * ax + ay * ay + az * az);
        float lb = std::sqrt(bx * bx + by * by + bz * bz);
        if (la < 0.25f || lb < 0.25f) return true;
        return ((ax * bx + ay * by + az * bz) / (la * lb)) < std::cos(degThresh * kDegToRad);
    }
    static Action Decide(Mode prevMode, Mode wantMode, bool taskFinished,
                         uint32_t lastIssueMs, uint32_t nowMs, bool aimShifted) {
        if (wantMode == Mode::Idle) return (prevMode != Mode::Idle) ? Action::ClearToIdle : Action::Keep;
        const int32_t elapsed = (lastIssueMs == 0u) ? 0x7FFFFFFF : TimeDiffMs(nowMs, lastIssueMs);
        const bool isShoot = (wantMode == Mode::Shoot || wantMode == Mode::DriveByShoot);
        const bool isDrive = (wantMode == Mode::DriveByAim || wantMode == Mode::DriveByShoot);
        const uint32_t refreshMs = isDrive ? kDriveByRefreshMs : (isShoot ? kShootRefreshMs : kAimRefreshMs);
        const uint32_t turnMs    = isDrive ? kDriveByRefreshMs : (isShoot ? kShootTurnThrottleMs : kAimTurnThrottleMs);
        if (prevMode == wantMode && !taskFinished &&
            elapsed < static_cast<int32_t>(refreshMs) &&
            !(aimShifted && elapsed >= static_cast<int32_t>(turnMs))) return Action::Keep;
        switch (wantMode) {
            case Mode::Aim:          return Action::IssueAim;
            case Mode::Shoot:        return Action::IssueShoot;
            case Mode::DriveByAim:   return Action::IssueDriveByAim;
            case Mode::DriveByShoot: return Action::IssueDriveByShoot;
            default:                 return Action::Keep;
        }
    }
    static bool SanitizeAimPoint(float pedX, float pedY, float pedZ, float headingDeg,
                                 float& aimX, float& aimY, float& aimZ) {
        float dx = aimX - pedX, dy = aimY - pedY, dz = aimZ - pedZ;
        if (!WireSanitizer::IsValidWorldPos(aimX, aimY, aimZ) ||
            (std::fabs(aimX) < 0.1f && std::fabs(aimY) < 0.1f && std::fabs(aimZ) < 0.1f) ||
            (dx * dx + dy * dy + dz * dz < 1.0f)) {
            float rad = headingDeg * kDegToRad;
            aimX = pedX + (-std::sin(rad)) * 25.0f;
            aimY = pedY + ( std::cos(rad)) * 25.0f;
            aimZ = pedZ + 0.45f;
            return false;
        }
        return true;
    }
};

} // namespace policy
} // namespace gciv
