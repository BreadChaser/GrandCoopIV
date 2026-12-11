// Host unit tests for the pure sync policies in src/shared/sync_policies.hpp.
// Exit code 0 = all checks pass, non-zero = at least one failure.

#include "shared/sync_policies.hpp"
#include "shared/protocol.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

namespace {

int g_checks   = 0;
int g_failures = 0;

void Check(bool cond, const char* name) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::printf("FAIL: %s\n", name);
    }
}

void CheckNear(float a, float b, const char* name, float eps = 1e-4f) {
    ++g_checks;
    float diff = std::fabs(a - b);
    if (!(diff <= eps)) {
        ++g_failures;
        std::printf("FAIL: %s (got %.6f, want %.6f)\n", name, static_cast<double>(a),
                    static_cast<double>(b));
    }
}

constexpr uint32_t U32_MAX_V = 0xFFFFFFFFu;

// ---------------------------------------------------------------------------
// SnapshotRing
// ---------------------------------------------------------------------------
struct Pose {
    float x = 0, y = 0, z = 0;
};

void TestRingBasics() {
    gciv::policy::SnapshotRing<Pose> ring;
    Check(!ring.HasSamples(), "ring.empty.hasSamples");
    Check(ring.Size() == 0, "ring.empty.size");
    Pose out{};
    Check(!ring.Latest(out), "ring.empty.latest");
    float alpha = 0, extrap = 0;
    Pose a{}, b{};
    Check(!ring.Sample(1000, a, b, alpha, extrap), "ring.empty.sample");
    Check(alpha == 0.0f && extrap == 0.0f, "ring.empty.sample.outputsZeroed");

    ring.Push(Pose{1, 2, 3}, 1000);
    ring.Push(Pose{4, 5, 6}, 1100);
    Check(ring.HasSamples(), "ring.hasSamples");
    Check(ring.Size() == 2, "ring.size2");
    Check(ring.Latest(out) && out.x == 4.0f && out.y == 5.0f && out.z == 6.0f,
          "ring.latest");

    ring.Clear();
    Check(ring.Size() == 0 && !ring.HasSamples(), "ring.clear");
}

void TestRingCapacityOverflow() {
    gciv::policy::SnapshotRing<Pose> ring;
    for (int i = 0; i < 10; ++i) {
        ring.Push(Pose{static_cast<float>(i), 0, 0}, static_cast<uint32_t>(1000 + i * 100));
    }
    Check(ring.Size() == 8, "ring.overflow.sizeCapped");
    Pose out{};
    Check(ring.Latest(out) && out.x == 9.0f, "ring.overflow.latestIsNewest");
    // Oldest surviving sample is i=2 (t=1200): sampling before it holds it.
    float alpha = 0, extrap = 0;
    Pose a{}, b{};
    Check(ring.Sample(1000 + 90 + 50, a, b, alpha, extrap) && a.x == 2.0f && b.x == 2.0f,
          "ring.overflow.beforeOldestHoldsOldest");
}

void TestRingInterpolation() {
    gciv::policy::SnapshotRing<Pose> ring; // renderDelayMs = 90 by default
    ring.Push(Pose{10, 0, 0}, 1000);
    ring.Push(Pose{20, 0, 0}, 1100);
    ring.Push(Pose{30, 0, 0}, 1200);

    float alpha = 0, extrap = 0;
    Pose a{}, b{};

    // t = 1240 - 90 = 1150 -> bracket [1100, 1200], alpha = 0.5
    Check(ring.Sample(1240, a, b, alpha, extrap), "ring.interp.sample");
    Check(a.x == 20.0f && b.x == 30.0f, "ring.interp.bracketValues");
    CheckNear(alpha, 0.5f, "ring.interp.bracketAlpha");
    CheckNear(extrap, 0.0f, "ring.interp.bracketNoExtrap");

    // t = 1190 - 90 = 1100 -> exact hit on the first bracket sample: alpha 1
    Check(ring.Sample(1190, a, b, alpha, extrap) && a.x == 10.0f && b.x == 20.0f &&
          alpha == 1.0f && extrap == 0.0f, "ring.interp.exactHit");

    // t = 1050 - 90 = 960 -> before oldest: hold oldest, alpha 0
    Check(ring.Sample(1050, a, b, alpha, extrap) && a.x == 10.0f && b.x == 10.0f &&
          alpha == 0.0f && extrap == 0.0f, "ring.interp.beforeOldest");

    // t = 1400 - 90 = 1310 -> past newest by 110ms: alpha 1, extrap 0.11s
    Check(ring.Sample(1400, a, b, alpha, extrap) && a.x == 30.0f && b.x == 30.0f &&
          alpha == 1.0f, "ring.interp.pastNewestValues");
    CheckNear(extrap, 0.11f, "ring.interp.pastNewestExtrap");

    // t = 3000 - 90 = 2910 -> past newest by 1710ms: extrap clamped to 0.15s
    Check(ring.Sample(3000, a, b, alpha, extrap), "ring.interp.farPast.sample");
    CheckNear(extrap, 0.15f, "ring.interp.extrapClamped");
}

void TestRingCustomDelay() {
    gciv::policy::SnapshotRing<Pose> ring;
    ring.renderDelayMs = 200;
    ring.Push(Pose{1, 0, 0}, 1000);
    ring.Push(Pose{2, 0, 0}, 1100);

    float alpha = 0, extrap = 0;
    Pose a{}, b{};
    // t = 1250 - 200 = 1050 -> bracket [1000,1100], alpha 0.5
    Check(ring.Sample(1250, a, b, alpha, extrap) && a.x == 1.0f && b.x == 2.0f &&
          std::fabs(alpha - 0.5f) < 1e-4f, "ring.customDelay.bracket");
    // t = 1000 - 200 = 800 -> before oldest
    Check(ring.Sample(1000, a, b, alpha, extrap) && a.x == 1.0f && alpha == 0.0f,
          "ring.customDelay.beforeOldest");
}

void TestRingWraparound() {
    gciv::policy::SnapshotRing<Pose> ring;
    const uint32_t t1 = U32_MAX_V - 200;
    const uint32_t t2 = U32_MAX_V - 100;
    ring.Push(Pose{1, 0, 0}, t1);
    ring.Push(Pose{2, 0, 0}, t2);

    float alpha = 0, extrap = 0;
    Pose a{}, b{};

    // nowMs = t2 + 40 -> t = t2 - 50: bracket [t1, t2], alpha 0.5 across the wrap
    const uint32_t nowWrap = t2 + 40; // wraps past U32_MAX
    Check(ring.Sample(nowWrap, a, b, alpha, extrap) && a.x == 1.0f && b.x == 2.0f &&
          std::fabs(alpha - 0.5f) < 1e-4f, "ring.wrap.bracket");

    // nowMs small (after wrap), newest is just before U32_MAX: bounded extrapolation
    // t = 10 - 90 = U32_MAX - 79, newest = U32_MAX - 100 -> 21ms past newest.
    Check(ring.Sample(10, a, b, alpha, extrap) && a.x == 2.0f && alpha == 1.0f &&
          std::fabs(extrap - 0.021f) < 1e-4f, "ring.wrap.extrapolate");

    // nowMs far in the "past" relative to samples (negative diff) -> hold oldest
    Check(ring.Sample(U32_MAX_V - 260, a, b, alpha, extrap) && a.x == 1.0f && alpha == 0.0f,
          "ring.wrap.holdOldest");
}

void TestTeleportSnap() {
    using gciv::policy::ShouldTeleportSnap;
    Check(!ShouldTeleportSnap(18.0f, 0.0f, 0.0f), "snap.exactThresholdNotSnapped");
    Check(ShouldTeleportSnap(18.1f, 0.0f, 0.0f), "snap.justOverThreshold");
    Check(!ShouldTeleportSnap(10.0f, 10.0f, 0.0f), "snap.diagonalUnderThreshold");
    Check(ShouldTeleportSnap(10.0f, 10.0f, 10.0f, 15.0f), "snap.customThreshold");
    Check(!ShouldTeleportSnap(0.0f, 0.0f, 0.0f), "snap.zero");
    Check(ShouldTeleportSnap(-100.0f, 0.0f, 0.0f), "snap.negativeAxis");
}

// ---------------------------------------------------------------------------
// ExplosionDedupeGuard
// ---------------------------------------------------------------------------
void TestExplosionDedupe() {
    gciv::policy::ExplosionDedupeGuard guard;
    Check(!guard.IsDuplicate(0, 0, 0, 1000), "boom.emptyNotDuplicate");

    guard.Record(10.0f, 0.0f, 0.0f, 1000);
    Check(guard.IsDuplicate(10.5f, 0.0f, 0.0f, 1500), "boom.sameSpotWithinWindow");
    Check(guard.IsDuplicate(10.0f, 0.0f, 0.0f, 3000), "boom.exactWindowEdgeIsDuplicate");
    Check(!guard.IsDuplicate(10.0f, 0.0f, 0.0f, 3001), "boom.justOutsideWindow");
    Check(!guard.IsDuplicate(15.0f, 0.0f, 0.0f, 1500), "boom.outsideRadius");
    Check(guard.IsDuplicate(14.4f, 0.0f, 0.0f, 1500), "boom.justInsideRadius");
    Check(!guard.IsDuplicate(10.0f, 0.0f, 0.0f, 900), "boom.futureSampleNotDuplicate");
    Check(!guard.IsDuplicate(10.0f, 0.0f, 0.0f, 1500, 1.0f, 100), "boom.customParamsReject");
    Check(guard.IsDuplicate(10.2f, 0.0f, 0.0f, 1050, 1.0f, 100), "boom.customParamsAccept");
}

void TestExplosionRingExpiry() {
    gciv::policy::ExplosionDedupeGuard guard;
    // 17 records at the same spot, 100ms apart: ring holds the last 16.
    for (int i = 0; i < 17; ++i) {
        guard.Record(0.0f, 0.0f, 0.0f, static_cast<uint32_t>(i * 100));
    }
    // t=1700: entries from t=100..1600 are within the 2000ms window.
    Check(guard.IsDuplicate(0.0f, 0.0f, 0.0f, 1700), "boomRing.stillDuplicateAfterOverflow");
    // t=4000: every entry older than 2000ms -> expired.
    Check(!guard.IsDuplicate(0.0f, 0.0f, 0.0f, 4000), "boomRing.expiredAfterWindow");

    guard.Clear();
    Check(!guard.IsDuplicate(0.0f, 0.0f, 0.0f, 4000), "boomRing.clear");
}

void TestExplosionWraparound() {
    gciv::policy::ExplosionDedupeGuard guard;
    guard.Record(0.0f, 0.0f, 0.0f, U32_MAX_V - 100);
    Check(guard.IsDuplicate(0.0f, 0.0f, 0.0f, U32_MAX_V), "boomWrap.duplicateBeforeWrap");
    Check(guard.IsDuplicate(0.0f, 0.0f, 0.0f, 50), "boomWrap.duplicateAfterWrap");
    Check(!guard.IsDuplicate(0.0f, 0.0f, 0.0f, 2200), "boomWrap.expiredAfterWrap");
}

// ---------------------------------------------------------------------------
// WantedSyncGuard
// ---------------------------------------------------------------------------
void TestWantedGuard() {
    gciv::policy::WantedSyncGuard guard;
    Check(guard.ShouldApplyHostWanted(3, 0, false, 1000), "wanted.hostDiffersApplies");
    Check(!guard.ShouldApplyHostWanted(3, 3, false, 1000), "wanted.hostSameSkips");
    Check(guard.ShouldApplyHostWanted(0, 3, false, 1000), "wanted.hostClearsLocalApplies");
    Check(!guard.ShouldApplyHostWanted(5, 0, true, 1000), "wanted.cutsceneBlocks");

    guard.MarkCleared(1000);
    Check(!guard.ShouldApplyHostWanted(2, 0, false, 1000 + 3999), "wanted.suppressedInsideWindow");
    Check(!guard.ShouldApplyHostWanted(2, 0, false, 5000), "wanted.suppressedAtExactEdge");
    Check(guard.ShouldApplyHostWanted(2, 0, false, 5001), "wanted.appliesAfterWindow");
    // Suppression only blocks Host raising stars, never Host clearing them.
    Check(guard.ShouldApplyHostWanted(0, 3, false, 1100), "wanted.hostClearNotBlocked");
    Check(!guard.ShouldApplyHostWanted(0, 0, false, 1100), "wanted.hostClearSameStillSkips");

    gciv::policy::WantedSyncGuard g2;
    g2.MarkCleared(U32_MAX_V - 500);
    Check(!g2.ShouldApplyHostWanted(2, 0, false, 1000), "wanted.wrap.suppressedAfterWrap");
    Check(g2.ShouldApplyHostWanted(2, 0, false, 4000), "wanted.wrap.appliesAfterWrapWindow");

    gciv::policy::WantedSyncGuard g3;
    g3.MarkCleared(1000, 1000);
    Check(!g3.ShouldApplyHostWanted(1, 0, false, 1999), "wanted.customSuppressInside");
    Check(!g3.ShouldApplyHostWanted(1, 0, false, 2000), "wanted.customSuppressExactEdge");
    Check(g3.ShouldApplyHostWanted(1, 0, false, 2001), "wanted.customSuppressJustOutside");

    g3.Clear();
    Check(g3.ShouldApplyHostWanted(1, 0, false, 1500), "wanted.clearRearms");
}

// ---------------------------------------------------------------------------
// RadioSyncGuard
// ---------------------------------------------------------------------------
void TestRadioGuard() {
    using gciv::policy::RadioSyncGuard;
    Check(RadioSyncGuard::IsValidStationIndex(0), "radio.valid0");
    Check(RadioSyncGuard::IsValidStationIndex(31), "radio.valid31");
    Check(!RadioSyncGuard::IsValidStationIndex(32), "radio.invalid32");
    Check(!RadioSyncGuard::IsValidStationIndex(200), "radio.invalid200");
    Check(!RadioSyncGuard::IsValidStationIndex(254), "radio.invalid254");
    Check(RadioSyncGuard::IsValidStationIndex(255), "radio.valid255Off");

    RadioSyncGuard guard;
    Check(guard.ShouldApplyRemoteStation(5, 3, false, 1000), "radio.passengerApplies");
    Check(!guard.ShouldApplyRemoteStation(5, 5, false, 1000), "radio.sameStationSkips");
    Check(!guard.ShouldApplyRemoteStation(5, 3, true, 1000), "radio.driverAuthoritative");
    Check(!guard.ShouldApplyRemoteStation(40, 3, false, 1000), "radio.invalidRemoteSkips");
    Check(guard.ShouldApplyRemoteStation(255, 3, false, 1000), "radio.radioOffApplies");

    guard.NoteLocalTune(7, 1000);
    Check(guard.LastAppliedStation() == 7, "radio.localTuneTracked");
    Check(!guard.ShouldApplyRemoteStation(5, 7, false, 1000 + 7999), "radio.graceInside");
    Check(!guard.ShouldApplyRemoteStation(5, 7, false, 9000), "radio.graceExactEdge");
    Check(guard.ShouldApplyRemoteStation(5, 7, false, 9001), "radio.graceExpired");

    RadioSyncGuard g2;
    g2.NoteLocalTune(3, U32_MAX_V - 1000);
    Check(!g2.ShouldApplyRemoteStation(9, 3, false, 1000), "radio.wrap.graceInsideAfterWrap");
    Check(g2.ShouldApplyRemoteStation(9, 3, false, 8000), "radio.wrap.graceExpiredAfterWrap");

    RadioSyncGuard g3;
    g3.NoteLocalTune(1, 1000, 500);
    Check(!g3.ShouldApplyRemoteStation(2, 1, false, 1499), "radio.customGraceInside");
    Check(!g3.ShouldApplyRemoteStation(2, 1, false, 1500), "radio.customGraceExactEdge");
    Check(g3.ShouldApplyRemoteStation(2, 1, false, 1501), "radio.customGraceJustOutside");

    g3.Clear();
    Check(g3.ShouldApplyRemoteStation(2, 1, false, 1200), "radio.clearRearms");
    Check(g3.LastAppliedStation() == 255, "radio.clearResetsStation");

    g3.NoteRemoteApplied(12);
    Check(g3.LastAppliedStation() == 12, "radio.remoteAppliedTracked");
}

// ---------------------------------------------------------------------------
// EntityPriorityRanker
// ---------------------------------------------------------------------------
void TestPriorityRanker() {
    using gciv::policy::EntityPriorityRanker;

    EntityPriorityRanker::PlayerAnchor anchors[] = {
        { 0.0f, 0.0f, 0.0f },
        { 10.0f, 0.0f, 0.0f },
        { 5.0f, 5.0f, 5.0f },
    };
    CheckNear(EntityPriorityRanker::MinDistToPlayers(1.0f, 0.0f, 0.0f, anchors, 3), 1.0f,
              "rank.minDist.nearestAnchor");
    CheckNear(EntityPriorityRanker::MinDistToPlayers(20.0f, 0.0f, 0.0f, anchors, 3), 10.0f,
              "rank.minDist.farEntity");
    CheckNear(EntityPriorityRanker::MinDistToPlayers(5.0f, 5.0f, 5.0f, anchors, 3), 0.0f,
              "rank.minDist.onAnchor");
    CheckNear(EntityPriorityRanker::MinDistToPlayers(0.0f, 0.0f, 0.0f, nullptr, 0),
              EntityPriorityRanker::kNoAnchorDist, "rank.minDist.noAnchors");
    CheckNear(EntityPriorityRanker::MinDistToPlayers(0.0f, 0.0f, 0.0f, anchors, 0),
              EntityPriorityRanker::kNoAnchorDist, "rank.minDist.zeroCount");

    const float d = 50.0f;
    float plain     = EntityPriorityRanker::ScoreVehicle(d, false, false, false, false);
    float occupied  = EntityPriorityRanker::ScoreVehicle(d, false, false, false, true);
    float mission   = EntityPriorityRanker::ScoreVehicle(d, false, false, true, false);
    float wingman   = EntityPriorityRanker::ScoreVehicle(d, false, true, false, false);
    float hostVeh   = EntityPriorityRanker::ScoreVehicle(d, true, false, false, false);
    CheckNear(plain, 50.0f, "rank.veh.plain");
    CheckNear(occupied, -450.0f, "rank.veh.occupied");
    CheckNear(mission, -1950.0f, "rank.veh.mission");
    CheckNear(wingman, -4950.0f, "rank.veh.wingman");
    CheckNear(hostVeh, -9950.0f, "rank.veh.host");
    Check(hostVeh < wingman && wingman < mission && mission < occupied && occupied < plain,
          "rank.veh.ordering");
    CheckNear(EntityPriorityRanker::ScoreVehicle(d, true, true, true, true),
              50.0f - 17500.0f, "rank.veh.stacked");

    float pPlain  = EntityPriorityRanker::ScorePed(d, false, false, false, false);
    float pVeh    = EntityPriorityRanker::ScorePed(d, false, false, false, true);
    float pWeapon = EntityPriorityRanker::ScorePed(d, false, false, true, false);
    float pCombat = EntityPriorityRanker::ScorePed(d, true, false, false, false);
    float pShoot  = EntityPriorityRanker::ScorePed(d, false, true, false, false);
    CheckNear(pPlain, 50.0f, "rank.ped.plain");
    CheckNear(pVeh, -750.0f, "rank.ped.inVeh");
    CheckNear(pWeapon, -1450.0f, "rank.ped.weapon");
    CheckNear(pCombat, -4950.0f, "rank.ped.combat");
    CheckNear(pShoot, -4950.0f, "rank.ped.shooting");
    Check(pCombat < pWeapon && pWeapon < pVeh && pVeh < pPlain, "rank.ped.ordering");
    Check(pShoot == pCombat, "rank.ped.shootingEqualsCombat");
}

// ---------------------------------------------------------------------------
// CollisionAndDamageGuard
// ---------------------------------------------------------------------------
void TestCollisionDamageGuard() {
    using gciv::policy::CollisionAndDamageGuard;

    Check(CollisionAndDamageGuard::ShouldRelaxRemotePlayerCollision(1.0f, false, false),
          "coll.relax.bothOnFootClose");
    Check(CollisionAndDamageGuard::ShouldRelaxRemotePlayerCollision(0.0f, false, false),
          "coll.relax.sameSpot");
    Check(!CollisionAndDamageGuard::ShouldRelaxRemotePlayerCollision(1.15f, false, false),
          "coll.relax.atThreshold");
    Check(CollisionAndDamageGuard::ShouldRelaxRemotePlayerCollision(1.14f, false, false),
          "coll.relax.justUnderThreshold");
    Check(!CollisionAndDamageGuard::ShouldRelaxRemotePlayerCollision(-0.5f, false, false),
          "coll.relax.negativeDist");
    Check(!CollisionAndDamageGuard::ShouldRelaxRemotePlayerCollision(0.5f, true, false),
          "coll.relax.remoteInVeh");
    Check(!CollisionAndDamageGuard::ShouldRelaxRemotePlayerCollision(0.5f, false, true),
          "coll.relax.localInVeh");
    Check(!CollisionAndDamageGuard::ShouldRelaxRemotePlayerCollision(0.5f, true, true),
          "coll.relax.bothInVeh");

    Check(!CollisionAndDamageGuard::ShouldRelayPartnerVehicleDamage(true, false, false, 0),
          "dmg.inVehIdleNoRelay");
    Check(!CollisionAndDamageGuard::ShouldRelayPartnerVehicleDamage(true, false, true, 123),
          "dmg.inVehMeleeNoRelay");
    Check(CollisionAndDamageGuard::ShouldRelayPartnerVehicleDamage(true, true, false, 0),
          "dmg.inVehShootingRelays");
    Check(!CollisionAndDamageGuard::ShouldRelayPartnerVehicleDamage(false, false, false, 0),
          "dmg.onFootIdleNoRelay");
    Check(CollisionAndDamageGuard::ShouldRelayPartnerVehicleDamage(false, true, false, 0),
          "dmg.onFootShootingRelays");
    Check(CollisionAndDamageGuard::ShouldRelayPartnerVehicleDamage(false, false, true, 0),
          "dmg.onFootMeleeRelays");
    Check(CollisionAndDamageGuard::ShouldRelayPartnerVehicleDamage(false, false, false, 7),
          "dmg.onFootWeaponRelays");

    Check(!CollisionAndDamageGuard::IsWithinLethalBlowGrace(0, 100), "lethal.unarmedZero");
    Check(CollisionAndDamageGuard::IsWithinLethalBlowGrace(1000, 1000), "lethal.atHit");
    Check(CollisionAndDamageGuard::IsWithinLethalBlowGrace(1000, 1599), "lethal.inside");
    Check(CollisionAndDamageGuard::IsWithinLethalBlowGrace(1000, 1600), "lethal.exactEdge");
    Check(!CollisionAndDamageGuard::IsWithinLethalBlowGrace(1000, 1601), "lethal.outside");
    Check(!CollisionAndDamageGuard::IsWithinLethalBlowGrace(1000, 999), "lethal.beforeHit");
    Check(!CollisionAndDamageGuard::IsWithinLethalBlowGrace(1000, 5000), "lethal.longAfter");
    Check(CollisionAndDamageGuard::IsWithinLethalBlowGrace(U32_MAX_V - 100, 100),
          "lethal.wraparound");
    Check(!CollisionAndDamageGuard::IsWithinLethalBlowGrace(U32_MAX_V - 100, 600),
          "lethal.wraparoundExpired");
    Check(CollisionAndDamageGuard::IsWithinLethalBlowGrace(1000, 1300, 300),
          "lethal.customGraceInside");
    Check(!CollisionAndDamageGuard::IsWithinLethalBlowGrace(1000, 1301, 300),
          "lethal.customGraceOutside");
}

// ---------------------------------------------------------------------------
// CrashThrottlePolicy
// ---------------------------------------------------------------------------
void TestCrashThrottleLog() {
    gciv::policy::CrashThrottlePolicy p;
    Check(p.AllowLog(1000), "crashThrottle.firstFaultLogs");
    Check(!p.AllowLog(1001), "crashThrottle.immediateRepeatSuppressed");
    Check(!p.AllowLog(2999), "crashThrottle.insideIntervalSuppressed");
    Check(p.AllowLog(3000), "crashThrottle.atExactIntervalLogs");
    Check(!p.AllowLog(3500), "crashThrottle.secondRepeatSuppressed");
    Check(p.AllowLog(5000), "crashThrottle.afterIntervalLogs");

    // Custom interval
    gciv::policy::CrashThrottlePolicy p2;
    Check(p2.AllowLog(1000, 500), "crashThrottle.customFirstLogs");
    Check(!p2.AllowLog(1499, 500), "crashThrottle.customInside");
    Check(p2.AllowLog(1500, 500), "crashThrottle.customEdge");
}

void TestCrashThrottleBurst() {
    gciv::policy::CrashThrottlePolicy p;
    for (int i = 0; i < 9; ++i) {
        p.NoteFault(static_cast<uint32_t>(1000 + i * 10));
    }
    Check(!p.IsTickPaused(1090), "crashThrottle.burst.notPausedUnderLimit");
    Check(p.ConsecutiveFaults() == 9, "crashThrottle.burst.countsTo9");

    // 10th consecutive fault engages the 5000ms cooldown and restarts counting
    p.NoteFault(1100);
    Check(p.IsTickPaused(1100), "crashThrottle.burst.pausedAtLimit");
    Check(p.IsTickPaused(6099), "crashThrottle.burst.pausedInsideCooldown");
    Check(p.IsTickPaused(6100), "crashThrottle.burst.pausedAtExactEdge");
    Check(!p.IsTickPaused(6101), "crashThrottle.burst.resumesAfterCooldown");
    Check(p.ConsecutiveFaults() == 0, "crashThrottle.burst.counterResetAfterCooldown");

    // A clean tick breaks the burst before the limit
    gciv::policy::CrashThrottlePolicy p2;
    for (int i = 0; i < 9; ++i) p2.NoteFault(static_cast<uint32_t>(i));
    p2.NoteSuccess();
    Check(p2.ConsecutiveFaults() == 0, "crashThrottle.successBreaksBurst");
    p2.NoteFault(100);
    Check(!p2.IsTickPaused(100), "crashThrottle.success.noPauseAfterReset");
}

void TestCrashThrottleWraparound() {
    gciv::policy::CrashThrottlePolicy p;
    // Log throttle across the 32-bit timestamp wrap
    Check(p.AllowLog(U32_MAX_V - 500), "crashThrottle.wrap.firstLogs");
    Check(!p.AllowLog(U32_MAX_V - 400), "crashThrottle.wrap.insideSuppressed");
    Check(p.AllowLog(1600), "crashThrottle.wrap.afterWrapLogs"); // +2100ms past first

    // Cooldown across the wrap: fault burst triggers at U32_MAX-100, cooldown
    // until (U32_MAX-100)+5000 = 4900 (wrapped).
    gciv::policy::CrashThrottlePolicy p2;
    for (int i = 0; i < 10; ++i) p2.NoteFault(U32_MAX_V - 100);
    Check(p2.IsTickPaused(0), "crashThrottle.wrap.pausedAfterWrap");
    Check(p2.IsTickPaused(4899), "crashThrottle.wrap.pausedInsideWrappedCooldown");
    Check(!p2.IsTickPaused(4901), "crashThrottle.wrap.resumedAfterWrappedCooldown");

    // Reset clears everything
    p.Reset();
    p2.Reset();
    Check(p.AllowLog(10), "crashThrottle.reset.logRearms");
    Check(!p2.IsTickPaused(10), "crashThrottle.reset.cooldownCleared");
    Check(p2.ConsecutiveFaults() == 0, "crashThrottle.reset.counterCleared");
}

void TestVehicleDamageMask() {
    using gciv::policy::VehicleDamageMask;
    uint8_t packed = VehicleDamageMask::Pack(0x05u, 0x0Au);
    Check(VehicleDamageMask::TyreBits(packed) == 0x05u, "vehDmg.tyreBits");
    Check(VehicleDamageMask::DoorBits(packed) == 0x0Au, "vehDmg.doorBits");
    Check(VehicleDamageMask::IsTyreBurst(packed, 0), "vehDmg.tyre0");
    Check(!VehicleDamageMask::IsTyreBurst(packed, 1), "vehDmg.tyre1");
    Check(VehicleDamageMask::IsTyreBurst(packed, 2), "vehDmg.tyre2");
    Check(!VehicleDamageMask::IsTyreBurst(packed, 3), "vehDmg.tyre3");
    Check(!VehicleDamageMask::IsDoorBroken(packed, 0), "vehDmg.door0");
    Check(VehicleDamageMask::IsDoorBroken(packed, 1), "vehDmg.door1");
    Check(!VehicleDamageMask::IsDoorBroken(packed, 2), "vehDmg.door2");
    Check(VehicleDamageMask::IsDoorBroken(packed, 3), "vehDmg.door3");
    Check(!VehicleDamageMask::IsTyreBurst(packed, -1), "vehDmg.tyreNegOob");
    Check(!VehicleDamageMask::IsDoorBroken(packed, 4), "vehDmg.doorHighOob");
    Check(VehicleDamageMask::Pack(0xFFu, 0xFFu) == 0xFFu, "vehDmg.maskClamps");
}

void TestVehicleDoorOpenPolicy() {
    using gciv::policy::VehicleDoorOpenPolicy;

    // Opening: newly set bits only.
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x00u, 0x01u) == 0x01u, "vehDoor.openFL");
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x00u, 0x0Fu) == 0x0Fu, "vehDoor.openAllFour");
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x01u, 0x03u) == 0x02u, "vehDoor.openSecondOnly");
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x03u, 0x01u) == 0x00u, "vehDoor.noOpenOnClose");

    // Closing: newly cleared bits only.
    Check(VehicleDoorOpenPolicy::DiffToShut(0x01u, 0x00u) == 0x01u, "vehDoor.shutFL");
    Check(VehicleDoorOpenPolicy::DiffToShut(0x0Fu, 0x00u) == 0x0Fu, "vehDoor.shutAllFour");
    Check(VehicleDoorOpenPolicy::DiffToShut(0x03u, 0x01u) == 0x02u, "vehDoor.shutSecondOnly");
    Check(VehicleDoorOpenPolicy::DiffToShut(0x00u, 0x01u) == 0x00u, "vehDoor.noShutOnOpen");

    // Hood (bit 4) and trunk (bit 5) are part of the 6-door mask.
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x00u, 0x10u) == 0x10u, "vehDoor.openHood");
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x00u, 0x20u) == 0x20u, "vehDoor.openTrunk");
    Check(VehicleDoorOpenPolicy::DiffToShut(0x30u, 0x00u) == 0x30u, "vehDoor.shutHoodTrunk");

    // High bits (6..7) must be masked out of both directions.
    Check(VehicleDoorOpenPolicy::DiffToOpen(0x00u, 0xC0u) == 0x00u, "vehDoor.maskHighOpen");
    Check(VehicleDoorOpenPolicy::DiffToShut(0xC0u, 0x00u) == 0x00u, "vehDoor.maskHighShut");
    Check(VehicleDoorOpenPolicy::DiffToOpen(0xC0u, 0xFFu) == 0x3Fu, "vehDoor.maskOpenMixed");
    Check(VehicleDoorOpenPolicy::DiffToShut(0xFFu, 0xC0u) == 0x3Fu, "vehDoor.maskShutMixed");
}

void TestVehicleWindowPolicy() {
    using gciv::policy::VehicleWindowPolicy;

    Check(VehicleWindowPolicy::kMaxWindowCount == 4, "vehWin.maxCount");
    Check(VehicleWindowPolicy::kAllWindowsMask == 0x0Fu, "vehWin.allMask");

    // Initial intact -> broken broadcasts every newly shattered window.
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x00u, 0x0Fu) == 0x0Fu, "vehWin.initialAllBroken");
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x00u, 0x01u) == 0x01u, "vehWin.initialFL");
    Check(VehicleWindowPolicy::ShouldBroadcast(0x00u, 0x02u), "vehWin.shouldBroadcastNew");

    // Repeated already-broken state must not re-broadcast.
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x0Fu, 0x0Fu) == 0x00u, "vehWin.repeatNoDiff");
    Check(!VehicleWindowPolicy::ShouldBroadcast(0x03u, 0x03u), "vehWin.repeatNoBroadcast");

    // Upper bits (4..7) are masked out of both masks.
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x00u, 0xF0u) == 0x00u, "vehWin.maskUpperCur");
    Check(VehicleWindowPolicy::DiffNewlySmashed(0xF0u, 0xFFu) == 0x0Fu, "vehWin.maskUpperMixed");
    Check(VehicleWindowPolicy::DiffNewlySmashed(0xF0u, 0xF0u) == 0x00u, "vehWin.maskUpperRepeat");

    // Repair reset: mask drops to zero, then a fresh smash broadcasts again.
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x0Fu, 0x00u) == 0x00u, "vehWin.repairNoDiff");
    Check(!VehicleWindowPolicy::ShouldBroadcast(0x0Fu, 0x00u), "vehWin.repairNoBroadcast");
    Check(VehicleWindowPolicy::DiffNewlySmashed(0x00u, 0x0Fu) == 0x0Fu, "vehWin.resmashAfterRepair");
}

void TestWeaponPolicy() {
    using gciv::policy::IsValidGiveableWeapon;
    Check(!IsValidGiveableWeapon(0u), "weapon.rejectZero");
    Check(IsValidGiveableWeapon(1u), "weapon.acceptMin");
    Check(IsValidGiveableWeapon(7u), "weapon.acceptMid");
    Check(IsValidGiveableWeapon(36u), "weapon.acceptMax");
    Check(!IsValidGiveableWeapon(37u), "weapon.rejectAboveMax");
    Check(!IsValidGiveableWeapon(46u), "weapon.rejectUnarmed46");
    Check(!IsValidGiveableWeapon(U32_MAX_V), "weapon.rejectSentinel");
}

void TestScriptObjectSyncPolicy() {
    using gciv::policy::ScriptObjectSyncPolicy;
    Check(!ScriptObjectSyncPolicy::ShouldReplicateObject(0u, 100.f, 100.f, 10.f, 100.f, 100.f, 10.f, true),
          "objSync.rejectZeroModel");
    Check(!ScriptObjectSyncPolicy::ShouldReplicateObject(0x1234u, 0.2f, -0.3f, 0.1f, 0.0f, 0.0f, 0.0f, true),
          "objSync.rejectOriginJunk");
    Check(ScriptObjectSyncPolicy::ShouldReplicateObject(0x1234u, 200.f, 100.f, 10.f, 100.f, 100.f, 10.f, true),
          "objSync.allowMissionWithin260m");
    Check(!ScriptObjectSyncPolicy::ShouldReplicateObject(0x1234u, 200.f, 100.f, 10.f, 100.f, 100.f, 10.f, false),
          "objSync.rejectFreeRoamBeyond85m");
    Check(ScriptObjectSyncPolicy::ShouldReplicateObject(0x1234u, 150.f, 100.f, 10.f, 100.f, 100.f, 10.f, false),
          "objSync.allowFreeRoamWithin85m");
    Check(!ScriptObjectSyncPolicy::HasMovedEnough(10.f, 10.f, 10.f, 10.1f, 10.1f, 10.0f),
          "objSync.smallJitterIgnored");
    Check(ScriptObjectSyncPolicy::HasMovedEnough(10.f, 10.f, 10.f, 10.5f, 10.0f, 10.0f),
          "objSync.realMoveDetected");

    // Heading change uses the shortest 360-degree arc.
    Check(!ScriptObjectSyncPolicy::HasHeadingChangedEnough(359.f, 1.f),
          "objSync.headingWrap359to1Small");
    Check(!ScriptObjectSyncPolicy::HasHeadingChangedEnough(1.f, 359.f),
          "objSync.headingWrap1to359Small");
    Check(ScriptObjectSyncPolicy::HasHeadingChangedEnough(0.f, 5.f),
          "objSync.headingFiveDegrees");
    Check(ScriptObjectSyncPolicy::HasHeadingChangedEnough(0.f, 355.f),
          "objSync.headingWrap0to355");
    Check(!ScriptObjectSyncPolicy::HasHeadingChangedEnough(10.f, 13.9f),
          "objSync.headingBelowThreshold");
    Check(ScriptObjectSyncPolicy::HasHeadingChangedEnough(10.f, 14.f),
          "objSync.headingAtThreshold");
}

void TestVehicleVisualPolicy() {
    using gciv::policy::VehicleVisualPolicy;

    CheckNear(VehicleVisualPolicy::EstimateSteerBias(90.0f, 0.5f), 0.0f,
              "vehVisual.steerStopped");
    CheckNear(VehicleVisualPolicy::EstimateSteerBias(45.0f, 10.0f), 0.5f,
              "vehVisual.steerLeft");
    CheckNear(VehicleVisualPolicy::EstimateSteerBias(-45.0f, 10.0f), -0.5f,
              "vehVisual.steerRight");
    CheckNear(VehicleVisualPolicy::EstimateSteerBias(900.0f, 10.0f), 0.55f,
              "vehVisual.steerClampHigh");
    CheckNear(VehicleVisualPolicy::EstimateSteerBias(-900.0f, 10.0f), -0.55f,
              "vehVisual.steerClampLow");

    Check(VehicleVisualPolicy::ShouldShowBrakeLights(0.0f, 0.2f, 0.016f, true),
          "vehVisual.brakeIdleDriver");
    Check(!VehicleVisualPolicy::ShouldShowBrakeLights(0.0f, 0.0f, 0.016f, false),
          "vehVisual.brakeEmptyParked");
    Check(!VehicleVisualPolicy::ShouldShowBrakeLights(5.0f, 6.0f, 0.016f, true),
          "vehVisual.brakeAccelerating");
    Check(VehicleVisualPolicy::ShouldShowBrakeLights(20.0f, 10.0f, 0.5f, true),
          "vehVisual.brakeHardBraking");
    Check(!VehicleVisualPolicy::ShouldShowBrakeLights(20.0f, 10.0f, 0.0f, false),
          "vehVisual.brakeZeroDt");
}

void TestRemoteAnimPolicy() {
    using gciv::policy::RemoteAnimPolicy;

    // Smooth enter: near, slow, no animation running yet.
    Check(RemoteAnimPolicy::ShouldUseSmoothCarEnter(3.0f, 1.0f, 0, 1000),
          "remoteAnim.enter.nearSlow");
    Check(RemoteAnimPolicy::ShouldUseSmoothCarEnter(5.0f, 2.0f, 0, 1000),
          "remoteAnim.enter.exactBoundary");
    Check(!RemoteAnimPolicy::ShouldUseSmoothCarEnter(5.1f, 1.0f, 0, 1000),
          "remoteAnim.enter.tooFar");
    Check(!RemoteAnimPolicy::ShouldUseSmoothCarEnter(3.0f, 2.1f, 0, 1000),
          "remoteAnim.enter.carMoving");

    // Running enter animation within / past the 1800ms timeout.
    Check(RemoteAnimPolicy::ShouldUseSmoothCarEnter(2.0f, 0.0f, 1000, 2799),
          "remoteAnim.enter.insideTimeout");
    Check(!RemoteAnimPolicy::ShouldUseSmoothCarEnter(2.0f, 0.0f, 1000, 2800),
          "remoteAnim.enter.timeoutEdge");
    Check(!RemoteAnimPolicy::ShouldUseSmoothCarEnter(2.0f, 0.0f, 1000, 2801),
          "remoteAnim.enter.pastTimeout");

    // 32-bit timestamp wraparound for the enter timeout.
    const uint32_t enterStart = U32_MAX_V - 500;
    Check(RemoteAnimPolicy::ShouldUseSmoothCarEnter(2.0f, 0.0f, enterStart, 500),
          "remoteAnim.enter.wrapInside");
    Check(!RemoteAnimPolicy::ShouldUseSmoothCarEnter(2.0f, 0.0f, enterStart, 2000),
          "remoteAnim.enter.wrapExpired");

    // Smooth exit: slow car and no animation running.
    Check(RemoteAnimPolicy::ShouldUseSmoothCarExit(1.0f, 0, 1000), "remoteAnim.exit.slow");
    Check(RemoteAnimPolicy::ShouldUseSmoothCarExit(2.0f, 0, 1000), "remoteAnim.exit.exactBoundary");
    Check(!RemoteAnimPolicy::ShouldUseSmoothCarExit(2.1f, 0, 1000), "remoteAnim.exit.carMoving");
    Check(RemoteAnimPolicy::ShouldUseSmoothCarExit(0.0f, 1000, 2399), "remoteAnim.exit.insideTimeout");
    Check(!RemoteAnimPolicy::ShouldUseSmoothCarExit(0.0f, 1000, 2400), "remoteAnim.exit.timeoutEdge");
    Check(!RemoteAnimPolicy::ShouldUseSmoothCarExit(0.0f, 1000, 2401), "remoteAnim.exit.pastTimeout");
    const uint32_t exitStart = U32_MAX_V - 300;
    Check(RemoteAnimPolicy::ShouldUseSmoothCarExit(0.0f, exitStart, 500), "remoteAnim.exit.wrapInside");
    Check(!RemoteAnimPolicy::ShouldUseSmoothCarExit(0.0f, exitStart, 2000), "remoteAnim.exit.wrapExpired");

    // Climb rising-edge trigger.
    Check(RemoteAnimPolicy::ShouldTriggerClimb(1.3f, 2.6f, false, false), "remoteAnim.climb.edge");
    Check(RemoteAnimPolicy::ShouldTriggerClimb(2.0f, 0.0f, false, false), "remoteAnim.climb.fastUp");
    Check(!RemoteAnimPolicy::ShouldTriggerClimb(1.3f, 2.6f, false, true), "remoteAnim.climb.alreadyClimbing");
    Check(!RemoteAnimPolicy::ShouldTriggerClimb(1.3f, 2.6f, true, false), "remoteAnim.climb.inAir");
    Check(!RemoteAnimPolicy::ShouldTriggerClimb(1.2f, 1.0f, false, false), "remoteAnim.climb.tooSlowVert");
    Check(!RemoteAnimPolicy::ShouldTriggerClimb(1.5f, 2.7f, false, false), "remoteAnim.climb.tooFastHoriz");
}

void TestCutsceneStagePolicy() {
    using gciv::policy::CutsceneStagePolicy;

    // Preload stages abort only on Host end with no queued follow-up.
    Check(CutsceneStagePolicy::ShouldAbortPreloadStage(1, true, false), "cutStage.abort.stage1");
    Check(CutsceneStagePolicy::ShouldAbortPreloadStage(2, true, false), "cutStage.abort.stage2");
    Check(CutsceneStagePolicy::ShouldAbortPreloadStage(3, true, false), "cutStage.abort.stage3");
    Check(!CutsceneStagePolicy::ShouldAbortPreloadStage(4, true, false), "cutStage.abort.stage4No");
    Check(!CutsceneStagePolicy::ShouldAbortPreloadStage(6, true, false), "cutStage.abort.stage6No");
    Check(!CutsceneStagePolicy::ShouldAbortPreloadStage(7, true, false), "cutStage.abort.stage7No");
    Check(!CutsceneStagePolicy::ShouldAbortPreloadStage(2, false, false), "cutStage.abort.hostStillIn");
    Check(!CutsceneStagePolicy::ShouldAbortPreloadStage(2, true, true), "cutStage.abort.hasQueued");

    // Stage 6 teardown choice; regression: Host-ended during settle must go to 7, not 5.
    Check(CutsceneStagePolicy::NextStageAfterClear(false, false) == 5, "cutStage.next.waitHost");
    Check(CutsceneStagePolicy::NextStageAfterClear(true, false) == 7, "cutStage.next.hostEndedRace");
    Check(CutsceneStagePolicy::NextStageAfterClear(false, true) == 7, "cutStage.next.queued");
    Check(CutsceneStagePolicy::NextStageAfterClear(true, true) == 7, "cutStage.next.both");

    // Wrap-safe Host-flag fallback unlock.
    Check(!CutsceneStagePolicy::ShouldFallbackUnlockFromHostFlag(0, 100000), "cutStage.fallback.zero");
    Check(!CutsceneStagePolicy::ShouldFallbackUnlockFromHostFlag(1000, 3499), "cutStage.fallback.under");
    Check(CutsceneStagePolicy::ShouldFallbackUnlockFromHostFlag(1000, 3500), "cutStage.fallback.atEdge");
    Check(CutsceneStagePolicy::ShouldFallbackUnlockFromHostFlag(1000, 4000), "cutStage.fallback.past");
    const uint32_t flagMs = U32_MAX_V - 1000;
    Check(!CutsceneStagePolicy::ShouldFallbackUnlockFromHostFlag(flagMs, 1000),
          "cutStage.fallback.wrapUnder");
    Check(CutsceneStagePolicy::ShouldFallbackUnlockFromHostFlag(flagMs, 1500),
          "cutStage.fallback.wrapAtEdge");
}

void TestCutsceneNamePolicy() {
    using gciv::policy::CutsceneNamePolicy;
    Check(CutsceneNamePolicy::IsValidCutsceneName("Rom3_a"), "cutName.validSimple");
    Check(CutsceneNamePolicy::IsValidCutsceneName("intro_1-b"), "cutName.validDashUnderscore");
    Check(!CutsceneNamePolicy::IsValidCutsceneName(nullptr), "cutName.rejectNull");
    Check(!CutsceneNamePolicy::IsValidCutsceneName(""), "cutName.rejectEmpty");
    Check(!CutsceneNamePolicy::IsValidCutsceneName("rom 3"), "cutName.rejectSpace");
    Check(!CutsceneNamePolicy::IsValidCutsceneName("rom\x01a"), "cutName.rejectControlChar");
    Check(!CutsceneNamePolicy::IsValidCutsceneName("rom\xFF"), "cutName.rejectHighByte");
    Check(!CutsceneNamePolicy::IsValidCutsceneName("../bad"), "cutName.rejectSlash");
    Check(!CutsceneNamePolicy::IsValidCutsceneName("a..b"), "cutName.rejectDotDot");
    char tooLong[49];
    for (int i = 0; i < 48; ++i) tooLong[i] = 'a';
    tooLong[48] = '\0';
    Check(!CutsceneNamePolicy::IsValidCutsceneName(tooLong), "cutName.rejectTooLong");
}

// Wire layout is frozen: a failing Check here means a struct size drifted.
static_assert(sizeof(gciv::PacketHeader) == 16, "PacketHeader wire size drifted");
static_assert(sizeof(gciv::PlayerStatePayload) == 72, "PlayerStatePayload wire size drifted");
static_assert(sizeof(gciv::SyncedVehicleData) == 68, "SyncedVehicleData wire size drifted");
static_assert(sizeof(gciv::SyncedPedData) == 64, "SyncedPedData wire size drifted");
static_assert(sizeof(gciv::WorldStatePayload) == 252, "WorldStatePayload wire size drifted");
static_assert(sizeof(gciv::CutsceneEventPayload) == 68, "CutsceneEventPayload wire size drifted");
static_assert(sizeof(gciv::CoopCmdPayload) == 88, "CoopCmdPayload wire size drifted");

void TestWireSanitizer() {
    using W = gciv::policy::WireSanitizer;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    Check(!W::IsFinite(nan), "sanitize.finite.nan");
    Check(!W::IsFinite(inf), "sanitize.finite.inf");
    Check(!W::IsFinite(-inf), "sanitize.finite.ninf");
    Check(W::IsFinite(0.0f), "sanitize.finite.zero");

    Check(W::IsValidWorldPos(0, 0, 0), "sanitize.pos.origin");
    Check(W::IsValidWorldPos(11999.0f, -11999.0f, 3999.0f), "sanitize.pos.inside");
    Check(!W::IsValidWorldPos(nan, 0, 0), "sanitize.pos.nan");
    Check(!W::IsValidWorldPos(0, inf, 0), "sanitize.pos.inf");
    Check(!W::IsValidWorldPos(12001.0f, 0, 0), "sanitize.pos.xTooFar");
    Check(!W::IsValidWorldPos(0, -12001.0f, 0), "sanitize.pos.yTooFar");
    Check(!W::IsValidWorldPos(0, 0, -501.0f), "sanitize.pos.zTooLow");
    Check(!W::IsValidWorldPos(0, 0, 4001.0f), "sanitize.pos.zTooHigh");

    Check(W::IsValidVelocity(0, 0, 0), "sanitize.vel.zero");
    Check(W::IsValidVelocity(400, 0, 0), "sanitize.vel.atMax");
    Check(!W::IsValidVelocity(401, 0, 0), "sanitize.vel.overMax");
    Check(!W::IsValidVelocity(nan, 0, 0), "sanitize.vel.nan");
    Check(!W::IsValidVelocity(300, 300, 0), "sanitize.vel.diagonalTooFast");

    float qx = 0, qy = 0, qz = 0, qw = 0;
    Check(!W::SanitizeQuat(qx, qy, qz, qw), "sanitize.quat.zeroRejected");
    Check(qx == 0 && qy == 0 && qz == 0 && qw == 1, "sanitize.quat.zeroFallbackIdentity");
    qx = nan; qy = 0; qz = 0; qw = 1;
    Check(!W::SanitizeQuat(qx, qy, qz, qw), "sanitize.quat.nanRejected");
    Check(qx == 0 && qy == 0 && qz == 0 && qw == 1, "sanitize.quat.nanFallbackIdentity");
    qx = 0; qy = 0; qz = 0; qw = 2;
    Check(W::SanitizeQuat(qx, qy, qz, qw), "sanitize.quat.normalAccepted");
    CheckNear(qw, 1.0f, "sanitize.quat.normalizedW");
    qx = 0.5f; qy = 0.5f; qz = 0.5f; qw = 0.5f;
    Check(W::SanitizeQuat(qx, qy, qz, qw), "sanitize.quat.unitAccepted");
    CheckNear(qx * qx + qy * qy + qz * qz + qw * qw, 1.0f, "sanitize.quat.unitLength");

    Check(W::SanitizeFinite(nan, 7.0f, 0.0f, 10.0f) == 7.0f, "sanitize.finite.nanFallback");
    Check(W::SanitizeFinite(-5.0f, 7.0f, 0.0f, 10.0f) == 0.0f, "sanitize.finite.clampLow");
    Check(W::SanitizeFinite(50.0f, 7.0f, 0.0f, 10.0f) == 10.0f, "sanitize.finite.clampHigh");
    Check(W::SanitizeFinite(3.0f, 7.0f, 0.0f, 10.0f) == 3.0f, "sanitize.finite.passthrough");
}

void TestCutsceneNameExhaustiveBytes() {
    using gciv::policy::CutsceneNamePolicy;
    for (int b = 0; b <= 0xFF; ++b) {
        char name[2] = { static_cast<char>(b), '\0' };
        bool expected = (b >= 0x21 && b <= 0x7E) && b != '/' && b != '\\';
        char label[48];
        std::snprintf(label, sizeof(label), "cutName.byte.0x%02X", b);
        Check(CutsceneNamePolicy::IsValidCutsceneName(name) == expected, label);
    }
    // Two-char names exercise the preceding-byte dot-dot rule too.
    for (int hi = 0; hi <= 0xFF; ++hi) {
        char name[3] = { 'a', static_cast<char>(hi), '\0' };
        // A 0x00 suffix just terminates the name early ("a" is valid).
        bool expected = (hi == 0) ||
                        ((hi >= 0x21 && hi <= 0x7E) && hi != '/' && hi != '\\');
        char label[48];
        std::snprintf(label, sizeof(label), "cutName.suffix.0x%02X", hi);
        Check(CutsceneNamePolicy::IsValidCutsceneName(name) == expected, label);
    }
}

void TestShouldRemotePedDuck() {
    using gciv::PF_AIMING;
    using gciv::PF_DUCKING;
    using gciv::PF_IN_COVER;
    using gciv::PF_IN_VEHICLE;
    using gciv::PF_MELEE;
    using gciv::policy::ShouldRemotePedDuck;

    Check(!ShouldRemotePedDuck(0u), "duck.none");
    Check(ShouldRemotePedDuck(PF_DUCKING), "duck.duckingOnly");
    Check(ShouldRemotePedDuck(PF_IN_COVER), "duck.coverOnly");
    Check(ShouldRemotePedDuck(PF_DUCKING | PF_IN_COVER), "duck.both");
    Check(!ShouldRemotePedDuck(PF_AIMING | PF_MELEE | PF_IN_VEHICLE), "duck.unrelatedFlags");
    // Cover combined with combat flags still ducks; unrelated high bits never leak in.
    Check(ShouldRemotePedDuck(PF_IN_COVER | (1u << 20)), "duck.coverWithHighBit");
    Check(!ShouldRemotePedDuck(1u << 11), "duck.bit11AloneDoesNotDuck");
}

void TestProtocolWireSizes() {
    using namespace gciv;
    Check(sizeof(PacketHeader) == 16, "wire.header.size");
    Check(sizeof(PlayerStatePayload) == 72, "wire.playerState.size");
    Check(sizeof(SyncedVehicleData) == 68, "wire.syncedVehicle.size");
    Check(sizeof(SyncedPedData) == 64, "wire.syncedPed.size");
    Check(sizeof(WorldStatePayload) == 252, "wire.worldState.size");
    Check(sizeof(CutsceneEventPayload) == 68, "wire.cutsceneEvent.size");
    Check(sizeof(CoopCmdPayload) == 88, "wire.coopCmd.size");
}

} // namespace

int main() {
    TestRingBasics();
    TestRingCapacityOverflow();
    TestRingInterpolation();
    TestRingCustomDelay();
    TestRingWraparound();
    TestTeleportSnap();
    TestExplosionDedupe();
    TestExplosionRingExpiry();
    TestExplosionWraparound();
    TestWantedGuard();
    TestRadioGuard();
    TestPriorityRanker();
    TestCollisionDamageGuard();
    TestCrashThrottleLog();
    TestCrashThrottleBurst();
    TestCrashThrottleWraparound();
    TestVehicleDamageMask();
    TestVehicleDoorOpenPolicy();
    TestVehicleWindowPolicy();
    TestWeaponPolicy();
    TestScriptObjectSyncPolicy();
    TestVehicleVisualPolicy();
    TestRemoteAnimPolicy();
    TestCutsceneStagePolicy();
    TestCutsceneNamePolicy();
    TestWireSanitizer();
    TestCutsceneNameExhaustiveBytes();
    TestShouldRemotePedDuck();
    TestProtocolWireSizes();

    std::printf("test_sync_policies: %d checks, %d failures\n", g_checks, g_failures);
    if (g_failures == 0) {
        std::printf("ALL PASS\n");
        return 0;
    }
    return 1;
}