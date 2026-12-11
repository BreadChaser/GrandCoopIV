// Host unit tests for the pure sync policies in src/shared/sync_policies.hpp.
// Exit code 0 = all checks pass, non-zero = at least one failure.

#include "shared/bowling_policy.hpp"
#include "shared/cutscene_policy.hpp"
#include "shared/mission_blip_policy.hpp"
#include "shared/mission_ped_outfit.hpp"
#include "shared/mission_seat_policy.hpp"
#include "shared/ped_combat_policy.hpp"
#include "shared/sync_policies.hpp"
#include "shared/protocol.hpp"
#include "session_policy_cases.hpp"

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

void TestMissionSeatPolicy() {
    using Seat = gciv::policy::MissionSeatPolicy;
    const uint16_t front = Seat::SeatBit(0);
    const uint16_t rearRight = Seat::SeatBit(2);
    Check(Seat::AlternatePassenger(3, front) == 2, "story passenger moves partner to the rear");
    Check(Seat::AlternatePassenger(3, front | rearRight) == 1, "the other rear seat may be used");
    Check(Seat::AlternatePassenger(1, front) == Seat::kNoSeat, "a full coupe or bike requires an exit");
    Check(Seat::AlternatePassenger(1, Seat::kDriverBit) == 0, "a bike passenger yields the driver to the host");
    Check(Seat::AlternatePassenger(0, Seat::kDriverBit) == Seat::kNoSeat, "a one-person vehicle requires an exit");
    Check(Seat::AlternatePassenger(4, front | rearRight | Seat::SeatBit(1)) == 3,
          "a boat uses its actual passenger capacity");
    Check(Seat::AlternatePassenger(4, 0x0Fu) == Seat::kNoSeat, "a full boat requires an exit");
    Check(Seat::SeatBit(-2) == 0 && Seat::SeatBit(8) == 0, "no seat or an invalid seat cannot claim the driver");
    Check(Seat::IsActive(0xFFFFFF00u, 0x100u), "a seat reservation survives tick wrap");
    Check(!Seat::IsActive(1000, 1000 + Seat::kClaimMs), "an unfulfilled reservation expires");
    Check(Seat::HostOwnsDriver(false, true, 0), "a partner cannot take steering from an original NPC driver");
    Check(Seat::HostOwnsDriver(false, false, Seat::kDriverBit), "a scripted driver has priority before getting in");
    Check(!Seat::HostOwnsDriver(false, false, front), "a passenger claim leaves steering with the partner");
}

void TestPedCombatPolicy() {
    using gciv::policy::PedCombatPolicy;
    const auto grazed = PedCombatPolicy::CaptureHit(200, 193, false, false, true);
    Check(grazed.damage == 7 && !grazed.lethal, "a graze relays the actual damage");
    const auto hurt = PedCombatPolicy::CaptureHit(245, 112, false, false, true);
    Check(hurt.damage == 133 && !hurt.lethal, "a heavy hit cannot turn into a lethal shot");
    const auto lethal = PedCombatPolicy::CaptureHit(105, 100, false, true, true);
    Check(lethal.damage == 5 && lethal.lethal, "a lethal hit from low health keeps its lethal marker");
    Check(PedCombatPolicy::CaptureHit(200, 100, false, true, false).damage == 0,
          "local crossfire cannot be credited to the partner");
    Check(PedCombatPolicy::CaptureHit(100, 100, true, true, true).damage == 0,
          "a corpse cannot repeat a lethal hit");
    Check(PedCombatPolicy::CaptureHit(200, 200, false, false, true).damage == 0,
          "a stale damage source cannot invent new damage");

    gciv::EntityDamagePayload report{};
    report.damage = 5;
    Check(PedCombatPolicy::DamageOnHost(report, 800) == 5,
          "the original ped loses the reported amount");
    report.isHeadshot = 1;
    Check(PedCombatPolicy::DamageOnHost(report, 800) >= 800,
          "a lethal hit can finish an original with more health than the replica");
    report.damage = 0;
    Check(PedCombatPolicy::DamageOnHost(report, 200) == 0,
          "a lethal flag alone cannot damage the original");

    constexpr uint16_t fighting = gciv::NPF_MISSION_PED | gciv::NPF_IN_COMBAT | gciv::NPF_SHOOTING;
    Check(PedCombatPolicy::ShouldRetaliate(fighting, 100, 2000, true, 14.0f),
          "an active mission gunman can fire back at the partner");
    Check(!PedCombatPolicy::ShouldRetaliate(gciv::NPF_MISSION_PED, 100, 2000, true, 14.0f),
          "idle mission actors keep following their scripted actions");
    Check(!PedCombatPolicy::ShouldRetaliate(fighting, 100, 3100, true, 14.0f),
          "retaliation expires if the partner stops attacking");
    Check(!PedCombatPolicy::ShouldRetaliate(fighting, 100, 2000, false, 14.0f),
          "retaliation cannot target a downed partner");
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

void TestWardrobeCodec() {
    using gciv::policy::WardrobeCodec;
    uint8_t draw[11] = { 0, 1, 2, 3, 4, 5, 10, 15, 25, 128, 255 };
    uint8_t tex[11]  = { 0, 2, 0, 1, 7, 3, 9,  14, 0,  42,  254 };
    char hex[WardrobeCodec::kHexLen + 1]{};
    WardrobeCodec::EncodeHex(draw, tex, hex);
    Check(std::strlen(hex) == WardrobeCodec::kHexLen, "wardrobe.hexLen");
    uint8_t outD[11]{}, outT[11]{};
    Check(WardrobeCodec::DecodeHex(hex, outD, outT), "wardrobe.decodeOk");
    for (int i = 0; i < 11; ++i) {
        Check(outD[i] == draw[i] && outT[i] == tex[i], "wardrobe.roundtrip");
    }
    Check(!WardrobeCodec::DecodeHex("SHORT", outD, outT), "wardrobe.rejectShort");
    Check(!WardrobeCodec::DecodeHex("ZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZ", outD, outT), "wardrobe.rejectNonHex");
    Check(!WardrobeCodec::DecodeHex(nullptr, outD, outT), "wardrobe.rejectNull");
}

void TestInterruptedPacedDialogue() {
    gciv::policy::ConversationAssembly dialogue;
    Check(dialogue.OnHeader(9, false, true, false, 2, 7, 1000, true), "cnvResume.header");
    dialogue.MarkPlaybackStarted(0);
    Check(!dialogue.HasResumeCue(1020), "cnvResume.neverReplayFirstLine");
    Check(dialogue.OnCue(9, 4, 17000), "cnvResume.fourthCue");
    dialogue.ObservePlaybackLine(4);
    Check(!dialogue.HasResumeCue(17001), "cnvResume.neverReplayInterruptedLine");
    Check(dialogue.OnCue(9, 5, 22000), "cnvResume.nextCue");
    Check(dialogue.HasResumeCue(22030) && dialogue.FirstPlaybackLine() == 5, "cnvResume.resumeFromFifthLine");
    Check(!dialogue.HasResumeCue(23200), "cnvResume.rejectStaleCue");
    dialogue.PrepareResume();
    dialogue.MarkPlaybackStarted(5);
    Check(dialogue.HoldNextLine(0), "cnvResume.holdPreloadedNextClip");
    Check(!dialogue.HasResumeCue(22040), "cnvResume.atMostOncePerCue");
    Check(dialogue.OnCue(9, 6, 24000) && dialogue.HasResumeCue(24010), "cnvResume.finalCue");
    Check(!dialogue.HoldNextLine(0), "cnvResume.releasePreloadedNextClipOnCue");
    dialogue.ObservePlaybackLine(1);
    Check(!dialogue.HasResumeCue(24011), "cnvResume.completedDoesNotRestart");
    dialogue.Reset();
    Check(!dialogue.HasResumeCue(24012), "cnvResume.abortClearsResumeState");
}

void TestMissionPedOutfit() {
    gciv::policy::MissionPedOutfit outfit;
    constexpr uint32_t merchant = 100, otherModel = 200;
    const uint8_t legacy[3] = {0, 0, 0};
    const uint8_t invalid[3] = {12, 2, 1};
    const uint8_t trousers[3] = {3, 2, 1};
    const uint8_t oldTrousers[3] = {3, 0, 0};
    const uint8_t shirt[3] = {2, 4, 0};
    outfit.Observe(merchant, 10, legacy);
    outfit.Observe(merchant, 11, invalid);
    Check(outfit.Pending(merchant, 2) == nullptr, "missionOutfit.legacyAndInvalidIgnored");

    outfit.Observe(merchant, 20, trousers);
    outfit.Observe(merchant, 19, shirt);
    outfit.Observe(merchant, 18, oldTrousers);
    const auto* pants = outfit.Pending(merchant, 2);
    Check(pants && pants->drawable == 2 && pants->texture == 1, "missionOutfit.latestTrousers");
    Check(outfit.Pending(merchant, 1) != nullptr, "missionOutfit.outOfOrderShirt");
    Check(outfit.Pending(otherModel, 2) == nullptr, "missionOutfit.wrongModel");
    outfit.MarkApplied(2);
    outfit.Observe(merchant, 21, trousers);
    Check(outfit.Pending(merchant, 2) == nullptr, "missionOutfit.unchangedSample");
    outfit.OnSpawn();
    Check(outfit.Pending(merchant, 2) != nullptr, "missionOutfit.reapplyOnRespawn");

    outfit.Observe(otherModel, 22, trousers);
    outfit.Observe(merchant, 21, shirt);
    Check(outfit.Pending(otherModel, 1) == nullptr, "missionOutfit.modelChangeClearsOldShirt");
    Check(outfit.Pending(merchant, 1) == nullptr, "missionOutfit.oldPacketCannotChangeModel");
    outfit.Observe(merchant, 25, trousers);
    outfit.Observe(merchant, 24, shirt);
    Check(outfit.Pending(merchant, 1) == nullptr, "missionOutfit.rejectPacketFromEarlierModelLifetime");
    outfit.Observe(merchant, 26, shirt);
    Check(outfit.Pending(merchant, 1) != nullptr, "missionOutfit.acceptNewModelComponent");
}

void TestVehicleWheelDrivePolicy() {
    using gciv::policy::VehicleWheelDrivePolicy;

    // QuatForwardXY: pure CCW yaw around +Z (0 = North/+Y, 90 = West/-X, 180 = South/-Y)
    float qFwdX = 0.0f, qFwdY = 0.0f;
    VehicleWheelDrivePolicy::QuatForwardXY(0.0f, 0.0f, 0.0f, 1.0f, qFwdX, qFwdY);
    CheckNear(qFwdX, 0.0f, "wheel.yaw0FwdX", 0.001f);
    CheckNear(qFwdY, 1.0f, "wheel.yaw0FwdY", 0.001f);

    const float kInvSqrt2 = 0.70710678f; // sin(45 deg) = cos(45 deg) -> pure 90 deg CCW yaw
    VehicleWheelDrivePolicy::QuatForwardXY(0.0f, 0.0f, kInvSqrt2, kInvSqrt2, qFwdX, qFwdY);
    CheckNear(qFwdX, -1.0f, "wheel.yaw90FwdX", 0.001f);
    CheckNear(qFwdY,  0.0f, "wheel.yaw90FwdY", 0.001f);

    VehicleWheelDrivePolicy::QuatForwardXY(0.0f, 0.0f, 1.0f, 0.0f, qFwdX, qFwdY);
    CheckNear(qFwdX,  0.0f, "wheel.yaw180FwdX", 0.001f);
    CheckNear(qFwdY, -1.0f, "wheel.yaw180FwdY", 0.001f);

    // ComputeForwardAndLateralError: car facing +Y, target ahead -> all along
    float fwdX = 0.0f, fwdY = 1.0f;
    float alongErr = 0.0f, latErr = 0.0f;
    VehicleWheelDrivePolicy::ComputeForwardAndLateralError(fwdX, fwdY, 0.0f, 10.0f, alongErr, latErr);
    CheckNear(alongErr, 10.0f, "wheel.alignedAhead", 0.01f);
    CheckNear(latErr, 0.0f, "wheel.alignedNoLateral", 0.01f);

    // Car facing +Y, target to the right (+X) -> all lateral
    VehicleWheelDrivePolicy::ComputeForwardAndLateralError(fwdX, fwdY, 5.0f, 0.0f, alongErr, latErr);
    CheckNear(alongErr, 0.0f, "wheel.perpendicularNoAlong", 0.01f);
    CheckNear(latErr, -5.0f, "wheel.perpendicularAllLateral", 0.01f);

    // Zero-length guard: fwdX=fwdY=0 -> 0/0
    VehicleWheelDrivePolicy::ComputeForwardAndLateralError(0.0f, 0.0f, 1.0f, 1.0f, alongErr, latErr);
    CheckNear(alongErr, 0.0f, "wheel.zeroGuardAlong", 0.01f);
    CheckNear(latErr, 0.0f, "wheel.zeroGuardLat", 0.01f);

    // ShouldUseVelocityDrive: fast enough, moving forward, close, low lateral error, small dz
    Check(VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, 5.0f, 1.0f, 0.5f, 0.3f), "wheel.shouldDriveFastClose");
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(0.5f, 0.5f, 1.0f, 0.5f, 0.3f), "wheel.rejectSlow");
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, -5.0f, 1.0f, 0.5f, 0.3f), "wheel.rejectReverse");
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, 0.3f, 1.0f, 0.5f, 0.3f), "wheel.rejectSidewaysDrift");
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, 5.0f, 5.0f, 0.5f, 0.3f), "wheel.rejectFar");
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, 5.0f, 1.0f, 2.0f, 0.3f), "wheel.rejectLateral");
    Check(!VehicleWheelDrivePolicy::ShouldUseVelocityDrive(5.0f, 5.0f, 1.0f, 0.5f, 1.0f), "wheel.rejectDz");

    // ComputeCorrectedForwardSpeed: clamp to [0, 55], floor at 0.2 when fwdSpeed >= 0.8
    CheckNear(VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(5.0f, 0.0f), 5.0f, "wheel.speedNeutral", 0.01f);
    CheckNear(VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(5.0f, 10.0f), 35.0f, "wheel.speedPositiveErr", 0.01f);
    Check(VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(5.0f, -100.0f) >= 0.2f, "wheel.speedFloorApplied");
    Check(VehicleWheelDrivePolicy::ComputeCorrectedForwardSpeed(100.0f, 0.0f) <= 55.0f, "wheel.speedClampMax");
}

void TestBowlingSync() {
    using gciv::policy::BowlingProp;
    using gciv::policy::BowlingScore;
    BowlingProp::Pose standing;
    BowlingProp::Pose fallen = standing;
    fallen.rotation = {1.0f, 0.0f, 0.0f, 0.0f};
    fallen.room = 0x12AB3456u;
    Check(fallen.Changed(standing), "bowling pin tipping over relays even without translation");
    char packet[64]{};
    fallen.Format(packet, sizeof(packet));
    BowlingProp::Pose replica;
    Check(replica.Parse(packet + 9) && !replica.Changed(fallen),
          "bowling wire pose preserves full orientation and room");
    replica.rotation[0] = -replica.rotation[0];
    Check(!replica.Changed(fallen), "bowling pose does not resend equivalent quaternion");
    Check(!replica.Parse("12AB3456:8000800080008000"), "bowling rejects zero quaternion");
    Check(!replica.Parse("12AB3456:800080008000XXXX"), "bowling rejects bad hex");
    Check(!replica.Parse("12AB3456:8000"), "bowling rejects truncated snapshots");

    BowlingScore board;
    board.Observe("TEN_PIN_04", .124f, .02f, 1);
    board.Observe("TEN_PIN_04", .11f, .152f, 8);
    board.Observe("TEN_PIN_24", .149f, .152f, -1);
    board.Observe("TEN_PIN_04", .131f, .24f, 8);
    board.Observe("TEN_PIN_04", .943f, .24f, 8);
    board.Observe("TEN_PIN_23", .11f, .39f, -1);
    board.Observe("TEN_PIN_04", .943f, .474f, 20);
    Check(board.rows[0].rolls[11] == '8' && board.rows[0].rolls[15] == '-',
          "bowling captures both roll cells from the native board");
    Check(board.rows[0].rolls[12] == 0 && board.rows[0].rolls[13] == 0,
          "bowling excludes header and per-frame subtotal from rolls");
    Check(board.rows[0].total == 8 && board.rows[1].total == 20 &&
              board.rows[1].rolls[11] == 'X', "bowling mirrors each player's cumulative score");
    board.Observe("TEN_PIN_25", .228f, .39f, -1);
    Check(board.rows[1].rolls[23] == '/', "bowling preserves spare marks");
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

    gciv::PlayerStatePayload prev{};
    gciv::PlayerStatePayload next{};
    next.posX = 3.0f;
    Check(!RemoteAnimPolicy::ShouldResetPlayerPose(prev, next, 18.0f), "remoteAnim.pose.keepSmoothMotion");
    next.posX = 36.0f;
    Check(RemoteAnimPolicy::ShouldResetPlayerPose(prev, next, 18.0f), "remoteAnim.pose.resetOnTeleport");
    next.posX = 0.0f;
    next.episode = 1;
    Check(RemoteAnimPolicy::ShouldResetPlayerPose(prev, next, 18.0f), "remoteAnim.pose.resetOnEpisodeChange");
    next.episode = 0;
    prev.flags = gciv::PF_DEAD;
    Check(RemoteAnimPolicy::ShouldResetPlayerPose(prev, next, 18.0f), "remoteAnim.pose.resetOnRespawn");

    Check(!RemoteAnimPolicy::ShouldCancelCarEnter(0, -2, 2, -1), "remoteAnim.enter.noPendingTask");
    Check(!RemoteAnimPolicy::ShouldCancelCarEnter(2, -1, 2, -1), "remoteAnim.enter.sameSeat");
    Check(RemoteAnimPolicy::ShouldCancelCarEnter(2, -1, 2, 0), "remoteAnim.enter.seatChanged");
    Check(RemoteAnimPolicy::ShouldCancelCarEnter(2, -1, 3, -1), "remoteAnim.enter.vehicleChanged");
    Check(RemoteAnimPolicy::ShouldCancelCarEnter(2, -1, 0, -2), "remoteAnim.enter.cancelOnFoot");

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

void TestLocalMissionStartPolicy() {
    using gciv::policy::ShouldBlockLocalMissionStart;
    Check(ShouldBlockLocalMissionStart(true, false, true),
          "a co-op partner cannot trigger a mission from an older local save");
    Check(!ShouldBlockLocalMissionStart(true, true, true),
          "the current mission host can start local story missions");
    Check(!ShouldBlockLocalMissionStart(false, false, true),
          "disconnect restores access to the local campaign");
    Check(!ShouldBlockLocalMissionStart(false, true, true),
          "offline play can start missions even if the previous role was host");
    Check(!ShouldBlockLocalMissionStart(true, false, false),
          "partner activities outside the mission launcher keep the native result");
}

void TestCutsceneStagePolicy() {
    using gciv::policy::CutsceneStagePolicy;
    Check(!CutsceneStagePolicy::IsNativePlayback(false, false),
          "native cutscene loading leaves gameplay available");
    Check(!CutsceneStagePolicy::IsNativePlayback(true, true),
          "a prepared but unstarted native cutscene leaves gameplay controls available");
    Check(CutsceneStagePolicy::IsNativePlayback(true, false),
          "a playing native cutscene hides gameplay controls");
    Check(!CutsceneStagePolicy::PreloadExpired(false, 100u, 7099u),
          "cutscene preload can wait for the authoritative start");
    Check(CutsceneStagePolicy::PreloadExpired(false, 100u, 7100u),
          "cutscene preload expires if host never starts");
    Check(!CutsceneStagePolicy::PreloadExpired(true, 100u, 7100u),
          "a confirmed cutscene cannot expire as a preload");
    Check(CutsceneStagePolicy::CanAcceptPreload(false, false, 0),
          "an idle partner accepts the next cutscene preload");
    Check(CutsceneStagePolicy::CanAcceptPreload(true, true, 7),
          "the next cutscene may queue after native cleanup");
    Check(CutsceneStagePolicy::CanAcceptPreload(true, true, 8),
          "the next cutscene may queue before restoring the partner profile");
    Check(!CutsceneStagePolicy::CanAcceptPreload(true, false, 7),
          "a preload cannot replace a cutscene the host has not ended");
    Check(CutsceneStagePolicy::CanAcceptPreload(true, true, 4),
          "a preload may queue while the partner finishes playing the previous cutscene");
    Check(CutsceneStagePolicy::CanAcceptPreload(true, true, 6),
          "a preload may queue while the partner's native cleanup is pending");
    Check(!CutsceneStagePolicy::CanAcceptPreload(true, true, 3),
          "a preload cannot stack behind an unfinished native load");
    Check(CutsceneStagePolicy::CanEndHostCutscene(true, 2000u, 2000u),
          "a different named scene can preload as soon as the previous host scene ends");
    Check(!CutsceneStagePolicy::CanEndHostCutscene(false, 2000u, 3499u),
          "an unnamed gap inside a multipart cutscene stays debounced");
    Check(CutsceneStagePolicy::CanEndHostCutscene(false, U32_MAX_V - 999u, 500u),
          "an unnamed gap can expire across tick wrap");

    // Preload stages abort only on Host end with no queued follow-up.
    Check(CutsceneStagePolicy::ShouldAbortPreloadStage(1, true, false), "cutStage.abort.stage1");
    Check(CutsceneStagePolicy::ShouldAbortPreloadStage(2, true, false), "cutStage.abort.stage2");
    Check(CutsceneStagePolicy::ShouldAbortPreloadStage(3, true, false), "cutStage.abort.stage3");
    Check(!CutsceneStagePolicy::ShouldAbortPreloadStage(4, true, false), "cutStage.abort.stage4No");
    Check(!CutsceneStagePolicy::ShouldAbortPreloadStage(6, true, false), "cutStage.abort.stage6No");
    Check(!CutsceneStagePolicy::ShouldAbortPreloadStage(7, true, false), "cutStage.abort.stage7No");
    Check(!CutsceneStagePolicy::ShouldAbortPreloadStage(2, false, false), "cutStage.abort.hostStillIn");
    Check(!CutsceneStagePolicy::ShouldAbortPreloadStage(2, true, true), "cutStage.abort.hasQueued");

    Check(!CutsceneStagePolicy::ShouldQueueReplacement(2), "cutStage.replace.beforeNativeInit");
    Check(CutsceneStagePolicy::ShouldQueueReplacement(3), "cutStage.queue.nativeLoading");
    Check(CutsceneStagePolicy::ShouldQueueReplacement(4), "cutStage.queue.nativePlaying");
    Check(!CutsceneStagePolicy::ShouldQueueReplacement(5), "cutStage.replace.standby");
    Check(CutsceneStagePolicy::ShouldQueueReplacement(6), "cutStage.queue.pendingNativeClear");
    Check(CutsceneStagePolicy::ShouldQueueReplacement(7), "cutStage.queue.afterNativeClear");
    Check(CutsceneStagePolicy::ShouldQueueReplacement(8), "cutStage.queue.duringRestore");
    Check(!CutsceneStagePolicy::CanClearNativeCutscene(true, false), "cutStage.noClear.activePlayback");
    Check(CutsceneStagePolicy::CanClearNativeCutscene(true, true), "cutStage.clear.nativeFinished");
    Check(CutsceneStagePolicy::CanClearNativeCutscene(false, false), "cutStage.clear.unplayedLoad");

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

    gciv::policy::LatestSequence cutsceneOrder;
    Check(cutsceneOrder.Accept(101) && !cutsceneOrder.Accept(100),
          "cutStage.order.newHostStartOutranksLateRoleUpdate");
    cutsceneOrder = {};
    Check(cutsceneOrder.Accept(100) && !cutsceneOrder.Accept(99) && cutsceneOrder.Accept(101),
          "cutStage.order.roleUpdateRejectsOldHostStart");
}

void TestCutsceneRoomPolicy() {
    using gciv::policy::CutsceneRoomPolicy;
    using Progress = CutsceneRoomPolicy::LoadProgress;
    Check(CutsceneRoomPolicy::AfterStagedLoadUpdate(true, false, 100u, 1899u) == Progress::Wait,
          "cutRoom.waitForOwnedStagedLoad");
    Check(CutsceneRoomPolicy::AfterStagedLoadUpdate(true, true, 100u, 450u) == Progress::Ready,
          "cutRoom.useLoadedScene");
    Check(CutsceneRoomPolicy::AfterStagedLoadUpdate(false, true, 100u, 450u) == Progress::LoadSynchronously,
          "cutRoom.ignoreOtherSceneLoad");
    Check(CutsceneRoomPolicy::AfterStagedLoadUpdate(true, false, 100u, 1900u) == Progress::LoadSynchronously,
          "cutRoom.fallBackWhenStagedLoadStalls");
    Check(CutsceneRoomPolicy::AfterStagedLoadUpdate(true, false, U32_MAX_V - 99u, 200u) == Progress::Wait,
          "cutRoom.waitAcrossTickWrap");
    Check(CutsceneRoomPolicy::IsNearScene(-391.4f, -1501.9f, 27.4f, -341.0f, -1493.0f, 24.0f),
          "cutRoom.acceptShipintroRoomForIntroCamera");
    Check(!CutsceneRoomPolicy::IsNearScene(772.5f, -208.4f, 5.9f, -341.0f, -1493.0f, 24.0f),
          "cutRoom.rejectShipintroRoomForRomanMission");
    Check(CutsceneRoomPolicy::IsNearScene(600.0f, -500.0f, 20.0f, 750.0f, -500.0f, 20.0f),
          "cutRoom.acceptDistanceBoundary");
    Check(!CutsceneRoomPolicy::IsNearScene(600.0f, -500.0f, 20.0f, 750.5f, -500.0f, 20.0f),
          "cutRoom.rejectOutsideDistance");
    Check(!CutsceneRoomPolicy::IsNearScene(0.0f, 0.0f, 0.0f, 60.0f, 60.0f, 20.0f),
          "cutRoom.rejectMissingSceneAnchor");
    Check(!CutsceneRoomPolicy::IsNearScene(60.0f, 60.0f, 20.0f, 0.0f, 0.0f, 0.0f),
          "cutRoom.rejectUnsetRoom");
    float x = 988.65f, y = -294.64f, z = 20.39f;
    CutsceneRoomPolicy::ApplyPreloadAnchor("FAU1_A", x, y, z);
    Check(x == 988.65f && y == -294.64f && z == 20.39f,
          "Crime and Punishment opens near the host");
    CutsceneRoomPolicy::ApplyPreloadAnchor("FAU1_B", x, y, z);
    Check(x == 1329.143f && y == -846.5187f && z == 7.1105f,
          "the second Crime and Punishment cutscene preloads at Faustin's house");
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

void TestWeaponSyncPolicy() {
    using namespace gciv::policy;
    // Unsafe projectile/unused/turret IDs rejected
    Check(!IsValidGiveableWeapon(6u), "wep.reject.rocket");
    Check(!IsValidGiveableWeapon(8u), "wep.reject.unused0");
    Check(!IsValidGiveableWeapon(19u), "wep.reject.fthrower");
    Check(!IsValidGiveableWeapon(20u), "wep.reject.minigun");
    Check(!IsValidGiveableWeapon(23u), "wep.reject.ep3");
    Check(!IsValidGiveableWeapon(25u), "wep.reject.ep5");
    Check(IsValidGiveableWeapon(7u), "wep.accept.pistol");
    Check(IsValidGiveableWeapon(29u), "wep.accept.tbogt44");
    Check(IsValidGiveableWeapon(36u), "wep.accept.sticky");

    // Slot mapping
    Check(WeaponSyncPolicy::SlotForWeapon(1u) == 1u, "wep.slot.bat");
    Check(WeaponSyncPolicy::SlotForWeapon(7u) == 2u, "wep.slot.pistol");
    Check(WeaponSyncPolicy::SlotForWeapon(10u) == 3u, "wep.slot.shotgun");
    Check(WeaponSyncPolicy::SlotForWeapon(12u) == 4u, "wep.slot.smg");
    Check(WeaponSyncPolicy::SlotForWeapon(14u) == 5u, "wep.slot.ak");
    Check(WeaponSyncPolicy::SlotForWeapon(16u) == 6u, "wep.slot.sniper");
    Check(WeaponSyncPolicy::SlotForWeapon(18u) == 7u, "wep.slot.rpg");
    Check(WeaponSyncPolicy::SlotForWeapon(4u) == 8u, "wep.slot.grenade");
    Check(WeaponSyncPolicy::SlotForWeapon(6u) == 0u, "wep.slot.invalid");

    // Codec round-trip & fuzz rejection
    char buf[48]{};
    Check(WeaponSyncPolicy::FormatSysBody(7u, 50u, true, buf, sizeof(buf)), "wep.fmt.pistol");
    WeaponSyncPolicy::WeaponGrantMsg parsed{};
    Check(WeaponSyncPolicy::ParseSysBody(buf, parsed), "wep.parse.pistol");
    Check(parsed.weaponId == 7u && parsed.ammo == 50u && parsed.notify, "wep.parse.pistol.vals");

    Check(WeaponSyncPolicy::FormatSysBody(18u, 50000u, false, buf, sizeof(buf)), "wep.fmt.clamp");
    Check(WeaponSyncPolicy::ParseSysBody(buf, parsed), "wep.parse.clamp");
    Check(parsed.ammo == 9999u && !parsed.notify, "wep.parse.clamp.vals");

    Check(WeaponSyncPolicy::ParseSysBody("WPN:7:50", parsed) && parsed.notify, "wep.parse.2arg");
    Check(WeaponSyncPolicy::ParseSysBody("WPN:1:0:1", parsed) && parsed.ammo == 1u, "wep.parse.melee0");
    Check(!WeaponSyncPolicy::ParseSysBody("WPN:7:0:1", parsed), "wep.reject.firearm0");
    Check(!WeaponSyncPolicy::ParseSysBody("WPN:6:5:1", parsed), "wep.reject.wire6");
    Check(!WeaponSyncPolicy::ParseSysBody("WPN:7:50:2", parsed), "wep.reject.badflag");
    Check(!WeaponSyncPolicy::ParseSysBody("WPN:7:50extra", parsed), "wep.reject.trailing");
    Check(!WeaponSyncPolicy::ParseSysBody("VDO:1:F", parsed), "wep.reject.wrongprefix");

    // WeaponInventoryDiff
    WeaponInventoryDiff diff;
    WeaponSyncPolicy::SlotSnapshot snap[WeaponSyncPolicy::kSlotCount]{};
    WeaponSyncPolicy::WeaponGrantMsg ev[WeaponSyncPolicy::kSlotCount]{};
    // Invalid poll doesn't arm baseline
    Check(diff.UpdateAndDiff(snap, false, ev) == 0u && !diff.IsBaselineReady(), "wep.diff.invalid");
    // First valid poll arms baseline silently
    snap[0] = {1u, 1u};
    Check(diff.UpdateAndDiff(snap, true, ev) == 0u && diff.IsBaselineReady(), "wep.diff.baseline");
    // Host acquires Pistol (ROMAN6) -> live notify=true
    snap[1] = {7u, 50u};
    size_t n = diff.UpdateAndDiff(snap, true, ev);
    Check(n == 1u && ev[0].weaponId == 7u && ev[0].ammo == 50u && ev[0].notify, "wep.diff.acquire");
    // Small ammo gain (+14) ignored, +15 emits notify=false
    snap[1] = {7u, 64u};
    Check(diff.UpdateAndDiff(snap, true, ev) == 0u, "wep.diff.smallammo");
    snap[1] = {7u, 65u};
    n = diff.UpdateAndDiff(snap, true, ev);
    Check(n == 1u && ev[0].ammo == 65u && !ev[0].notify, "wep.diff.ammo15");
    // Thrown (+1) emits immediately
    snap[7] = {4u, 3u};
    Check(diff.UpdateAndDiff(snap, true, ev) == 1u, "wep.diff.grenade");
    snap[7] = {4u, 4u};
    n = diff.UpdateAndDiff(snap, true, ev);
    Check(n == 1u && ev[0].weaponId == 4u && ev[0].ammo == 4u && !ev[0].notify, "wep.diff.grenade+1");
    // Host loses weapon on arrest -> 0 events, never strips Partner
    snap[1] = {0u, 0u};
    Check(diff.UpdateAndDiff(snap, true, ev) == 0u, "wep.diff.loss");

    // Partner apply decisions
    uint32_t targetAmmo = 0;
    Check(WeaponSyncPolicy::DecidePartnerApply(7u, 50u, false, 0u, 0u, false, targetAmmo) ==
          WeaponSyncPolicy::PartnerWeaponAction::GiveNewWeapon && targetAmmo == 50u, "wep.apply.new");
    Check(WeaponSyncPolicy::DecidePartnerApply(7u, 80u, true, 7u, 50u, false, targetAmmo) ==
          WeaponSyncPolicy::PartnerWeaponAction::UpgradeAmmoOnly && targetAmmo == 80u, "wep.apply.upgrade");
    Check(WeaponSyncPolicy::DecidePartnerApply(7u, 40u, true, 7u, 50u, false, targetAmmo) ==
          WeaponSyncPolicy::PartnerWeaponAction::None, "wep.apply.no_downgrade");
    Check(WeaponSyncPolicy::DecidePartnerApply(7u, 50u, false, 9u, 30u, false, targetAmmo) ==
          WeaponSyncPolicy::PartnerWeaponAction::None, "wep.apply.join_preserve_slot");
    Check(WeaponSyncPolicy::DecidePartnerApply(7u, 50u, false, 9u, 30u, true, targetAmmo) ==
          WeaponSyncPolicy::PartnerWeaponAction::GiveNewWeapon, "wep.apply.live_replace");
}

void TestPedVerticalAndBlipPolicies() {
    using namespace gciv::policy;
    // PedVerticalSyncPolicy
    Check(std::fabs(PedVerticalSyncPolicy::CenterZToFeetZ(33.9f) - 32.9f) < 1e-4f, "pedz.normal");
    Check(PedVerticalSyncPolicy::CenterZToFeetZ(-99.6f) > -100.0f, "pedz.sentinel_guard");
    Check(PedVerticalSyncPolicy::ShouldDeferVehiclePedSpawn(true, 100u, false), "pedz.defer_veh_ped");
    Check(!PedVerticalSyncPolicy::ShouldDeferVehiclePedSpawn(true, 100u, true), "pedz.ready_veh_ped");
    Check(PedVerticalSyncPolicy::ShouldSnapVerticalDrift(34.9f, 33.6f, 0.2f, false, false, false), "pedz.snap_float");
    Check(!PedVerticalSyncPolicy::ShouldSnapVerticalDrift(34.5f, 33.6f, 6.0f, false, false, false), "pedz.hill_ok");
    Check(!PedVerticalSyncPolicy::ShouldSnapVerticalDrift(35.0f, 33.6f, 0.5f, true, false, false), "pedz.dead_small");
    Check(PedVerticalSyncPolicy::ShouldSnapVerticalDrift(42.3f, 33.7f, 3.4f, true, false, false), "pedz.dead_roof");
    Check(PedVerticalSyncPolicy::CanApplyVerticalSnap(0xFFFFFF00u, 0x00000300u), "pedz.wrap_cooldown");
    Check(PedVerticalSyncPolicy::ShouldWakeSpawnPhysics(0xFFFFFF80u, false, 0x00000050u), "pedz.wrap_wake");

    // BlipColourPolicy (inverse of GTA IV 0x00904FD0)
    Check(BlipColourPolicy::HudColourToBlipColour(0) == 0, "blip.hud0");
    Check(BlipColourPolicy::HudColourToBlipColour(4) == 1, "blip.red");
    Check(BlipColourPolicy::HudColourToBlipColour(18) == 2, "blip.green");
    Check(BlipColourPolicy::HudColourToBlipColour(9) == 3, "blip.blue");
    Check(BlipColourPolicy::HudColourToBlipColour(3) == 4, "blip.white2");
    Check(BlipColourPolicy::HudColourToBlipColour(10) == 5, "blip.yellow");
    Check(BlipColourPolicy::HudColourToBlipColour(26) == 6, "blip.shift26");
    Check(BlipColourPolicy::HudColourToBlipColour(30) == 10, "blip.shift30");
    Check(BlipColourPolicy::HudColourToBlipColour(57) == 37, "blip.shift57");
    Check(BlipColourPolicy::HudColourToBlipColour(6) == 49, "blip.hud6");
    Check(BlipColourPolicy::HudColourToBlipColour(7) == 50, "blip.hud7");

    Check(MissionBlipPolicy::CanUseCarWash(true, false, 10), "blip.washFillsCleanGetawayObjective");
    Check(!MissionBlipPolicy::CanUseCarWash(true, true, 10), "blip.washYieldsToLockup");
    Check(!MissionBlipPolicy::CanUseCarWash(true, false, 0), "blip.ambientWashIgnored");
    Check(!MissionBlipPolicy::CanUseCarWash(false, false, 10), "blip.washIgnoredOutsideMission");

    // Mission ped priority beats closer ambient ped
    float sMission = EntityPriorityRanker::ScorePed(40.0f, false, false, false, false, true);
    float sAmbient = EntityPriorityRanker::ScorePed(5.0f, false, false, false, false, false);
    Check(sMission < sAmbient, "ranker.mission_beats_ambient");
}

void TestDriverSeatArbitrationPolicy() {
    using namespace gciv::policy;
    // Host authoritative driver detection
    Check(DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 637u, -1, 950u, 1000u), "drv.host_auth");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 637u, 0, 950u, 1000u), "drv.host_pass");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 638u, -1, 950u, 1000u), "drv.diff_veh");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, false, 637u, -1, 950u, 1000u), "drv.host_foot");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, false, true, 637u, -1, 950u, 1000u), "drv.no_state");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(0u, true, true, 0u, -1, 950u, 1000u), "drv.net0");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 637u, -1, 1000u, 5000u), "drv.stale");
    Check(DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 637u, -1, 0xFFFFFF80u, 0x00000020u), "drv.wrap_fresh");
    Check(!DriverSeatArbitrationPolicy::IsHostAuthoritativeDriver(637u, true, true, 637u, -1, 0xFFFFF000u, 0x00000100u), "drv.wrap_stale");

    // EvaluatePartnerInDriverSeat
    Check(DriverSeatArbitrationPolicy::EvaluatePartnerInDriverSeat(637u, true, true, 637u, -1, 950u, 1000u) ==
          DriverSeatArbitrationPolicy::PartnerDriverAction::YieldToPassenger, "drv.yield");
    Check(DriverSeatArbitrationPolicy::EvaluatePartnerInDriverSeat(637u, true, true, 637u, 0, 950u, 1000u) ==
          DriverSeatArbitrationPolicy::PartnerDriverAction::AllowLocalDrive, "drv.allow_when_host_pass");
    Check(DriverSeatArbitrationPolicy::EvaluatePartnerInDriverSeat(637u, true, true, 638u, -1, 950u, 1000u) ==
          DriverSeatArbitrationPolicy::PartnerDriverAction::AllowLocalDrive, "drv.allow_diff_veh");

    // Enter release & send & host accept guards
    Check(DriverSeatArbitrationPolicy::ShouldPartnerReleaseKinematicsOnEnter(false, true, false, false, false), "drv.enter_ok");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerReleaseKinematicsOnEnter(false, true, false, false, true), "drv.enter_host_auth");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerReleaseKinematicsOnEnter(false, true, false, true, false), "drv.enter_rem_drv");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerReleaseKinematicsOnEnter(false, true, true, false, false), "drv.enter_already_in");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerReleaseKinematicsOnEnter(true, true, false, false, false), "drv.enter_is_host");

    Check(DriverSeatArbitrationPolicy::ShouldPartnerSendVehicleUpdate(637u, true, false), "drv.send_ok");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerSendVehicleUpdate(637u, true, true), "drv.send_blocked");
    Check(!DriverSeatArbitrationPolicy::ShouldPartnerSendVehicleUpdate(637u, false, false), "drv.send_not_drv");
    Check(DriverSeatArbitrationPolicy::ShouldPartnerSendVehicleUpdate(0u, true, true), "drv.send_unsynced_ok");

    Check(!DriverSeatArbitrationPolicy::ShouldHostAcceptPartnerVehicleUpdate(true, true), "drv.host_reject");
    Check(DriverSeatArbitrationPolicy::ShouldHostAcceptPartnerVehicleUpdate(true, false), "drv.host_accept_pass");
    Check(DriverSeatArbitrationPolicy::ShouldHostAcceptPartnerVehicleUpdate(false, false), "drv.host_accept_pcar");

    Check(!DriverSeatArbitrationPolicy::CanRemotePedEnterDriverSeat(true), "drv.rem_block_local_drv");
    Check(DriverSeatArbitrationPolicy::CanRemotePedEnterDriverSeat(false), "drv.rem_allow");
    Check(DriverSeatArbitrationPolicy::IsPartnerOriginatedNetId(0x80010001u), "drv.partner_origin");
    Check(!DriverSeatArbitrationPolicy::IsPartnerOriginatedNetId(637u), "drv.host_origin");
    Check(DriverSeatArbitrationPolicy::CooldownElapsed(0u, 100u, 400u), "drv.cd_init");
    Check(!DriverSeatArbitrationPolicy::CooldownElapsed(1000u, 1200u, 400u), "drv.cd_wait");
    Check(DriverSeatArbitrationPolicy::CooldownElapsed(0xFFFFFF00u, 0x00000100u, 400u), "drv.cd_wrap");
}

static void TestHotReloadRidePolicy() {
    using Ride = gciv::policy::HotReloadRidePolicy;
    constexpr uint32_t model = 0xC703DB5Fu;
    Check(Ride::CanRestoreHostRide(true, true, true, model, model), "hotReloadRide.sameHostStillInRide");
    Check(!Ride::CanRestoreHostRide(false, true, true, model, model), "hotReloadRide.promotedPartner");
    Check(!Ride::CanRestoreHostRide(true, false, true, model, model), "hotReloadRide.formerHostRejoinsAsPartner");
    Check(!Ride::CanRestoreHostRide(true, true, false, model, model), "hotReloadRide.playerExitedRide");
    Check(!Ride::CanRestoreHostRide(true, true, true, model, model + 1), "hotReloadRide.handleReusedForOtherModel");
    Check(Ride::CanReserveHostRideNetId(648u, false), "hotReloadRide.preserveRomanTaxiNetId");
    Check(!Ride::CanReserveHostRideNetId(648u, true), "hotReloadRide.rejectConflictingNetMapping");
    Check(!Ride::CanReserveHostRideNetId(0u, false), "hotReloadRide.rejectMissingNetId");
    Check(!Ride::CanReserveHostRideNetId(0x81000007u, false), "hotReloadRide.rejectPartnerOriginNetId");
    Check(Ride::NextHostNetIdAfterReload(100u, 724u, 648u) == 724u, "hotReloadRide.keepAllocatorWatermark");
    Check(Ride::NextHostNetIdAfterReload(100u, 0u, 648u) == 649u, "hotReloadRide.legacyReservedRideIsNotReallocated");
    Check(Ride::NextHostNetIdAfterReload(725u, 724u, 648u) == 725u, "hotReloadRide.neverRewindAllocator");
    Check(Ride::NextHostNetIdAfterReload(100u, 0x81000008u, 0x81000007u) == 100u,
          "hotReloadRide.ignorePartnerAllocatorRange");
}

static void TestRideRoleHandoffPolicy() {
    using Ride = gciv::policy::RideRoleHandoffPolicy;
    Check(Ride::CanPreserveRide(311u, 0u, 1759, 0), "roleRide.promotedWingmanKeepsNetId");
    Check(Ride::CanPreserveRide(311u, 311u, 1759, 1759), "roleRide.sameMappingIsIdempotent");
    Check(!Ride::CanPreserveRide(311u, 100u, 1759, 0), "roleRide.respectsExistingHostMapping");
    Check(!Ride::CanPreserveRide(311u, 0u, 1759, 2094), "roleRide.rejectsDifferentVehicleAtNetId");
    Check(!Ride::CanPreserveRide(0u, 0u, 1759, 0), "roleRide.givesUntrackedCarANewId");
    Check(!Ride::CanPreserveRide(311u, 0u, 0, 0), "roleRide.requiresOccupiedCar");
    Check(Ride::WasSharedWithNewHost(311u, 311u, 5000u, 5100u), "roleRide.demotedPeerRetainsSharedCar");
    Check(!Ride::WasSharedWithNewHost(311u, 100u, 5000u, 5100u), "roleRide.differentCarIsNotAdopted");
    Check(!Ride::WasSharedWithNewHost(311u, 311u, 5000u, 7600u), "roleRide.staleShareCannotClaimVehicle");
}

static void TestVehicleOverrideLifecyclePolicy() {
    using gciv::policy::VehicleOverrideLifecyclePolicy;
    using Action = VehicleOverrideLifecyclePolicy::ExpiryAction;

    // Fresh entry always keeps driving kinematics
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(true, false, false, false, true) == Action::KeepAndDriveKinematics,
          "vol.fresh_host");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, false, false, true) == Action::KeepAndDriveKinematics,
          "vol.fresh_partner");

    // Exact Tony F10 regression (car 637): Host-origin car stale while protectLocal=true
    // MUST release Host override only (never DeleteCar, never leave stale entry to snap back on exit)
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(true, false, true, false, true) == Action::ReleaseHostOverrideOnly,
          "vol.host_origin_stale_protected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(true, false, true, false, false) == Action::ReleaseHostOverrideOnly,
          "vol.host_origin_stale_unprotected");

    // Partner-origin car on Host: protected -> promote/release override; unprotected -> delete
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(true, true, true, false, true) == Action::ReleaseHostOverrideOnly,
          "vol.partner_origin_host_stale_protected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(true, true, true, false, false) == Action::DeleteAndErase,
          "vol.partner_origin_host_stale_unprotected");

    // Partner side: stale while protectLocal -> keep car alive WITHOUT stale snap-back kinematics
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, true, false, true) == Action::KeepProtectedNoKinematics,
          "vol.partner_stale_protected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, true, true, true) == Action::KeepProtectedNoKinematics,
          "vol.partner_stale_far_protected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, false, true, true) == Action::KeepAndDriveKinematics,
          "vol.partner_fresh_far_protected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, true, false, false) == Action::DeleteAndErase,
          "vol.partner_stale_unprotected");
    Check(VehicleOverrideLifecyclePolicy::DecideExpiry(false, false, false, true, false) == Action::DeleteAndErase,
          "vol.partner_far_unprotected");

    // Expiry durations: Host-origin override expires fast (1500ms); nearby Partner stays 12000ms
    Check(VehicleOverrideLifecyclePolicy::ExpiryMs(true, false, 5.0f, true) == 1500u,
          "vol.exp_host_origin");
    Check(VehicleOverrideLifecyclePolicy::ExpiryMs(true, true, 5.0f, false) == 12000u,
          "vol.exp_partner_origin_near");
    Check(VehicleOverrideLifecyclePolicy::ExpiryMs(false, false, 10.0f, false) == 12000u,
          "vol.exp_partner_near");
    Check(VehicleOverrideLifecyclePolicy::ExpiryMs(false, false, 50.0f, true) == 5000u,
          "vol.exp_partner_important");
    Check(VehicleOverrideLifecyclePolicy::ExpiryMs(false, false, 50.0f, false) == 3500u,
          "vol.exp_partner_ambient");
}

static void TestConversationAssembly() {
    using gciv::policy::ConversationAssembly;
    using gciv::policy::ConversationPlaybackOwner;
    using gciv::policy::ConversationSource;
    using Route = ConversationSource::Route;

    ConversationSource source;
    Check(source.Classify(7u, 3u) == Route::Hold, "cnv.holdFragmentBeforeWelcome");
    Check(source.Update(7u, 12u, 1u), "cnv.initialHost");
    Check(source.Classify(7u, 3u) == Route::Apply, "cnv.applyStartupFragment");
    Check(source.Classify(12u, 4u) == Route::Drop, "cnv.dropLocalSender");
    Check(source.Classify(20u, 46u) == Route::Hold, "cnv.holdNewHostFragmentBeforeRole");
    Check(source.Update(20u, 12u, 44u), "cnv.activateReplacementHost");
    Check(source.Classify(7u, 41u) == Route::Drop, "cnv.dropDelayedOldHost");
    Check(source.Classify(20u, 46u) == Route::Apply, "cnv.applyEarlyReplacementFragment");
    Check(!source.Update(7u, 12u, 31u), "cnv.rejectStaleRole");
    Check(source.Classify(20u, 47u) == Route::Apply, "cnv.validAfterStaleRole");
    Check(source.Update(12u, 12u, 49u), "cnv.promotedLocalHost");
    Check(source.Classify(20u, 51u) == Route::Hold, "cnv.neverApplyRemoteWhileHost");
    Check(source.Update(20u, 12u, 52u), "cnv.sameHostStartsNewTenure");
    Check(source.Classify(20u, 47u) == Route::Drop, "cnv.dropOlderTenureOfSameHost");
    Check(source.Classify(20u, 53u) == Route::Apply, "cnv.applyCurrentTenure");

    ConversationAssembly restarted{};
    Check(restarted.OnHeader(5u, false, true, false, 0u, 1u, 100u), "cnv.oldHostConversation");
    restarted.started = true;
    Check(!restarted.OnHeader(1u, false, true, false, 0u, 1u, 110u), "cnv.oldEpochWouldRejectNewId");
    restarted.Reset();
    Check(restarted.OnLine(1u, 0u, 0u, 9, 0u, "R3_EA", nullptr, 110u), "cnv.newHostLowIdLine");
    Check(restarted.OnHeader(1u, false, true, false, 0u, 1u, 120u) && restarted.IsComplete(),
          "cnv.newHostLowIdReachesPlayback");

    ConversationPlaybackOwner playback;
    playback.Record(5u, 0xABCu, -1);
    Check(playback.Observe(0xABCu, 0) && playback.Id() == 5u, "cnv.recognizeOwnAudio");
    Check(!playback.Observe(0xABDu, 0) && playback.Id() == 0u, "cnv.preserveDifferentLocalAudio");
    playback.Record(5u, 0xABCu, 2);
    Check(!playback.Observe(0xABCu, -1), "cnv.preserveRestartedLocalAudio");
    playback.Record(5u, 0xABCu, 0);
    Check(!playback.Observe(0u, -1), "cnv.completedReplayCannotBeAborted");
    playback.Record(5u, 0u, -1);
    Check(playback.Id() == 0u, "cnv.failedStartDoesNotOwnLocalAudio");

    // 1. Out-of-order phone call reassembly: L1 -> K1 -> L0 -> S1 -> H -> S0
    ConversationAssembly a{};
    Check(!a.IsComplete(), "cnv.empty_not_complete");
    Check(a.OnLine(7u, 1u, 1u, 0, 5u | ConversationAssembly::kSplitSubKeyFlag,
                   "RP8_LONG_AUDIO_REF_01", nullptr, 1000u),
          "cnv.ooo_line1");
    Check(a.needSubKey[1], "cnv.needs_split_subkey");
    Check(a.OnSubKey(7u, 1u, "RP8_SUB_01", 1010u), "cnv.ooo_subkey1");
    Check(!a.needSubKey[1], "cnv.split_subkey_satisfied");
    Check(a.OnLine(7u, 0u, 0u, 2, 1u, "RP8_AA", "RP8_AA", 1020u), "cnv.ooo_line0");
    Check(a.OnSpeaker(7u, 1u, "ROMAN", 1030u), "cnv.ooo_spk1");
    Check(!a.IsComplete(), "cnv.not_complete_before_header");
    Check(a.OnHeader(7u, true, true, true, 2u, 2u, 1040u), "cnv.ooo_header");
    Check(!a.IsComplete(), "cnv.not_complete_missing_spk0");
    Check(a.OnSpeaker(7u, 0u, "NIKO", 1050u), "cnv.ooo_spk0");
    Check(a.IsComplete(), "cnv.ooo_complete");
    Check(a.isPhone && a.displaySub && a.addToBrief, "cnv.header_flags");
    Check(a.lines[1].flag == 5u && a.lines[1].listener == 0, "cnv.phone_earpiece_flag");
    Check(std::strcmp(a.lines[1].subKey, "RP8_SUB_01") == 0, "cnv.split_subkey_value");

    // 2. CNV2:K arriving BEFORE CNV2:L (reverse split order)
    ConversationAssembly b{};
    Check(b.OnHeader(10u, false, true, false, 1u, 1u, 2000u), "cnv.rev_hdr");
    Check(b.OnSpeaker(10u, 0u, "NIKO", 2005u), "cnv.rev_spk");
    Check(b.OnSubKey(10u, 0u, "SUB_FIRST", 2010u), "cnv.rev_subkey_first");
    Check(!b.IsComplete(), "cnv.rev_needs_line");
    Check(b.OnLine(10u, 0u, 0u, 9, 0u | ConversationAssembly::kSplitSubKeyFlag,
                   "AUDIO_SECOND", nullptr, 2015u),
          "cnv.rev_line_second");
    Check(b.IsComplete(), "cnv.rev_complete");
    Check(std::strcmp(b.lines[0].subKey, "SUB_FIRST") == 0, "cnv.rev_subkey_preserved");

    // 3. Stale convId rejected; newer convId preempts cleanly; OOB speaker/line rejected
    Check(!b.OnHeader(9u, false, true, false, 1u, 1u, 2020u), "cnv.reject_stale_convid");
    Check(!b.OnSpeaker(10u, 9u, "OOB", 2020u), "cnv.reject_oob_speaker");
    Check(!b.OnLine(10u, 50u, 0u, 9, 0u, "OOB", nullptr, 2020u), "cnv.reject_oob_line");
    Check(b.OnHeader(11u, false, true, false, 1u, 1u, 2100u), "cnv.preempt_newer");
    Check(b.convId == 11u && !b.IsComplete(), "cnv.preempt_reset_state");
    Check(!b.IsStale(7099u), "cnv.not_stale_at_4999ms");
    Check(b.IsStale(7100u), "cnv.stale_at_5000ms");

    // 4. Replay the current line and remaining lines when observation resumes.
    ConversationAssembly paced{};
    Check(paced.OnHeader(11u, false, true, false, 1u, 3u, 200u, true), "cnv paced header");
    paced.OnSpeaker(11u, 0u, "HOST", 210u);
    for (uint32_t line = 0; line < 3; ++line) paced.OnLine(11u, line, 0u, 9, 0, "LINE", nullptr, 220u);
    Check(paced.IsComplete() && paced.FirstPlaybackLine() == 0u, "cnv first line starts promptly");
    paced.started = true;
    Check(!paced.HoldNextLine(-1) && paced.HoldNextLine(0), "cnv lets the first line play then waits");
    Check(paced.OnCue(11u, 1u, 12010u) && !paced.HoldNextLine(0) && paced.HoldNextLine(1),
          "cnv next host cue advances one line without restarting native playback");
    Check(!paced.OnCue(11u, 1u, 12011u) && !paced.OnCue(11u, 0u, 12012u),
          "cnv rejects repeated and reordered old cues");
    Check(paced.OnCue(11u, 2u, 13000u) && !paced.HoldNextLine(1) && !paced.HoldNextLine(2),
          "cnv releases the final line and lets playback end");
    paced.Reset();
    Check(paced.OnCue(12u, 1u, 13001u) && paced.OnHeader(12u, false, true, false, 1u, 3u, 13002u, true) &&
              paced.FirstPlaybackLine() == 1, "cnv buffers host cue before header");
    paced.firstPlayedLine = 1;
    paced.started = true;
    Check(paced.HoldNextLine(0) && !paced.HoldNextLine(1), "cnv holds relative to the resumption line");
    Check(paced.OnHeader(13u, true, true, false, 1u, 3u, 13003u, true) && !paced.hostPaced,
          "cnv phone calls keep native conversation timing");

    Check(ConversationAssembly::FirstLineToRelay(-1, 4u) == 0u, "cnv.before_first_line");
    Check(ConversationAssembly::FirstLineToRelay(0, 4u) == 0u, "cnv.play_from_start");
    Check(ConversationAssembly::FirstLineToRelay(2, 4u) == 2u, "cnv.resume_current_line");
    Check(ConversationAssembly::FirstLineToRelay(3, 4u) == 3u, "cnv.resume_last_line");
    Check(ConversationAssembly::FirstLineToRelay(4, 4u) == 4u, "cnv.no_replay_after_last_line");
    Check(ConversationAssembly::FirstLineToRelay(50, 4u) == 4u, "cnv.no_replay_invalid_line");

    // Early abort vs normal completion
    Check(ConversationAssembly::ShouldAbortHostEarly(0, 4u), "cnv.abort_early_line0_of_4");
    Check(ConversationAssembly::ShouldAbortHostEarly(2, 4u), "cnv.abort_early_line2_of_4");
    Check(!ConversationAssembly::ShouldAbortHostEarly(3, 4u), "cnv.no_abort_on_last_line");
    Check(!ConversationAssembly::ShouldAbortHostEarly(-1, 4u), "cnv.no_abort_when_unstarted");

    // 5. ClearPrints suppression guard
    Check(ConversationAssembly::ShouldSuppressClearPrints(true, 0u, 5000u), "cnv.clrp_block_active");
    Check(ConversationAssembly::ShouldSuppressClearPrints(false, 4500u, 5000u), "cnv.clrp_block_grace");
    Check(!ConversationAssembly::ShouldSuppressClearPrints(false, 4000u, 5000u), "cnv.clrp_allow_after_grace");
    Check(!ConversationAssembly::ShouldSuppressClearPrints(false, 0u, 5000u), "cnv.clrp_allow_idle");
}

static void TestPassengerEntryPolicy() {
    using gciv::policy::PassengerEntryPolicy;

    // Teammate target selection
    Check(PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(1.3f, -1.0f), "pe.only_team");
    Check(PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(2.0f, 5.0f), "pe.team_closer");
    Check(PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(2.5f, 2.0f), "pe.within_tie_margin");
    Check(!PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(4.5f, 1.2f), "pe.other_closer");
    Check(!PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(7.0f, -1.0f), "pe.out_of_range");
    Check(!PassengerEntryPolicy::IsTeammateVehicleBestEnterTarget(std::numeric_limits<float>::quiet_NaN(), 2.0f), "pe.nan");

    // Redirect gating
    Check(PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, true, false, true, true, true), "pe.redir_ok");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(false, false, true, false, true, true, true), "pe.redir_disc");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, true, true, false, true, true, true), "pe.redir_inveh");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, false, false, true, true, true), "pe.redir_noctrl");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, true, true, true, true, true), "pe.redir_menu");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, true, false, false, true, true), "pe.redir_nopress");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, true, false, true, false, true), "pe.redir_notbest");
    Check(!PassengerEntryPolicy::ShouldRedirectEnterToPassenger(true, false, true, false, true, true, false), "pe.redir_full");

    // Double-tap / moving snap
    Check(!PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(false, 0u, 1000u, 0.0f), "pe.first_tap_walk");
    Check(PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(true, 1000u, 2000u, 0.0f), "pe.double_tap_warp");
    Check(!PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(true, 1000u, 3600u, 0.0f), "pe.late_tap_walk");
    Check(!PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(false, 1000u, 1500u, 0.0f), "pe.diff_veh_walk");
    Check(PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(false, 0u, 1000u, 5.0f), "pe.moving_warp");
    Check(PassengerEntryPolicy::ShouldWarpIntoPassengerSeat(true, 0xFFFFF800u, 0x00000100u, 0.0f), "pe.wrap_warp");

    // Synced ped seat reservation freshness + ambient vacate
    Check(PassengerEntryPolicy::IsSyncedPedReservingSeat(true, false, 737u, 0, 737u, 0u, 1000u, 2000u, true, false), "pe.res_mission");
    Check(!PassengerEntryPolicy::IsSyncedPedReservingSeat(true, true, 737u, 0, 737u, 0u, 1000u, 2000u, true, true), "pe.res_dead");
    Check(!PassengerEntryPolicy::IsSyncedPedReservingSeat(true, false, 737u, 0, 737u, 0u, 1000u, 5000u, true, true), "pe.res_stale");
    Check(!PassengerEntryPolicy::IsSyncedPedReservingSeat(true, false, 737u, 0, 737u, 0u, 1000u, 2000u, false, false), "pe.res_ambient_vacated");
    Check(PassengerEntryPolicy::IsSyncedPedReservingSeat(true, false, 737u, 0, 737u, 0u, 1000u, 2000u, false, true), "pe.res_ambient_inveh");

    // Safe seat preference
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(1u, 0x1u, true, false) == 0, "pe.2door_mission");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x7u, true, false) == 2, "pe.4door_mission_rr");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x3u, true, false) == 1, "pe.4door_mission_rl");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x1u, true, false) == 0, "pe.4door_mission_fr_fallback");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x7u, false, false) == 0, "pe.freeroam_fr");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x7u, false, true) == 2, "pe.freeroam_front_res_rr");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(3u, 0x7u, true, false, 1) == 1, "pe.requested_seat");
    Check(PassengerEntryPolicy::ChooseSafePassengerSeat(0u, 0x0u, false, false) == -1, "pe.no_seats");
}

static void TestVehiclePedSeatPolicy() {
    using gciv::policy::VehiclePedSeatPolicy;
    using Act = VehiclePedSeatPolicy::PartnerVehiclePedAction;

    // Seat keys
    Check(VehiclePedSeatPolicy::MakeSeatKey(0u, -1) == 0ull, "vps.key_zero_veh");
    Check(VehiclePedSeatPolicy::MakeSeatKey(7021u, -2) == 0ull, "vps.key_onfoot");
    Check(VehiclePedSeatPolicy::MakeSeatKey(7021u, 8) == 0ull, "vps.key_oob");
    uint64_t kDrv = VehiclePedSeatPolicy::MakeSeatKey(7021u, -1);
    uint64_t kP0  = VehiclePedSeatPolicy::MakeSeatKey(7021u, 0);
    uint64_t kOth = VehiclePedSeatPolicy::MakeSeatKey(7022u, -1);
    Check(kDrv != 0ull && kP0 != 0ull && kDrv != kP0 && kDrv != kOth, "vps.key_distinct");

    // Host ambient driver netId reuse across 70-95m churn
    Check(VehiclePedSeatPolicy::ShouldHostReuseSeatNetId(false, 7021u, -1, 7297u, false), "vps.host_reuse_ambient");
    Check(!VehiclePedSeatPolicy::ShouldHostReuseSeatNetId(false, 7021u, -1, 7297u, true), "vps.host_no_steal_alive");
    Check(!VehiclePedSeatPolicy::ShouldHostReuseSeatNetId(true, 7021u, -1, 7297u, false), "vps.host_no_reuse_mission");
    Check(!VehiclePedSeatPolicy::ShouldHostReuseSeatNetId(false, 7021u, -2, 7297u, false), "vps.host_no_reuse_onfoot");
    Check(!VehiclePedSeatPolicy::ShouldHostReuseSeatNetId(false, 0u, -1, 7297u, false), "vps.host_no_reuse_zero_veh");

    // Partner seat winner deduplication
    Check(VehiclePedSeatPolicy::ShouldCandidateReplaceSeatWinner(2000u, false, 10u, 1500u, true, 99u), "vps.win_newer");
    Check(!VehiclePedSeatPolicy::ShouldCandidateReplaceSeatWinner(1500u, true, 99u, 2000u, false, 10u), "vps.win_older_loses");
    Check(VehiclePedSeatPolicy::ShouldCandidateReplaceSeatWinner(0x00000050u, false, 10u, 0xFFFFFFF0u, false, 99u), "vps.win_wrap");
    Check(VehiclePedSeatPolicy::ShouldCandidateReplaceSeatWinner(2000u, true, 10u, 2000u, false, 99u), "vps.win_high_prio_tie");
    Check(VehiclePedSeatPolicy::ShouldCandidateReplaceSeatWinner(2000u, false, 50u, 2000u, false, 49u), "vps.win_higher_netid_tie");

    // Partner Pass 3 vehicle ped verification
    Check(VehiclePedSeatPolicy::DecidePartnerVehiclePedAction(false, false, false, false) == Act::NotVehiclePed, "vps.act_onfoot");
    Check(VehiclePedSeatPolicy::DecidePartnerVehiclePedAction(true, false, false, false) == Act::DeleteAndDefer, "vps.act_missing_car");
    Check(VehiclePedSeatPolicy::DecidePartnerVehiclePedAction(true, true, false, true) == Act::DeleteAndDefer, "vps.act_human_blocked");
    Check(VehiclePedSeatPolicy::DecidePartnerVehiclePedAction(true, true, false, false) == Act::AttemptWarp, "vps.act_attempt_warp");
    Check(VehiclePedSeatPolicy::DecidePartnerVehiclePedAction(true, true, true, false) == Act::KeepInVehicle, "vps.act_keep_in_car");

    // Aligned Partner ped expiry (ambient vehicle ped < 3500ms car expiry!)
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(false, false, true, true, 5.0f, 20u) == 1500u, "vps.exp_unspawned");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, true, false, false, 5.0f, 52u) == 1500u, "vps.exp_dead_pressure");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, true, false, false, 5.0f, 20u) == 7000u, "vps.exp_dead_normal");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, false, false, true, 5.0f, 20u) == 2500u, "vps.exp_ambient_veh");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, false, true, true, 5.0f, 20u) == 12000u, "vps.exp_mission_near");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, false, true, true, 40.0f, 20u) == 6000u, "vps.exp_mission_far");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, false, false, false, 10.0f, 20u) == 4500u, "vps.exp_ambient_foot_near");
    Check(VehiclePedSeatPolicy::PartnerPedExpiryMs(true, false, false, false, 40.0f, 20u) == 3500u, "vps.exp_ambient_foot_far");
}

static void TestAimShootAnimPolicy() {
    using ASP = gciv::policy::AimShootAnimPolicy;

    // Weapon classification
    Check(ASP::IsRangedFirearm(7u) && ASP::IsRangedFirearm(10u) && ASP::IsRangedFirearm(13u) &&
          ASP::IsRangedFirearm(14u) && ASP::IsRangedFirearm(16u) && ASP::IsRangedFirearm(18u), "asp.ranged_valid");
    Check(!ASP::IsRangedFirearm(0u) && !ASP::IsRangedFirearm(3u) && !ASP::IsRangedFirearm(4u) &&
          !ASP::IsRangedFirearm(6u) && !ASP::IsRangedFirearm(19u) && !ASP::IsRangedFirearm(46u), "asp.ranged_reject");
    Check(ASP::IsDriveByWeapon(7u) && ASP::IsDriveByWeapon(9u) && ASP::IsDriveByWeapon(12u) &&
          ASP::IsDriveByWeapon(13u) && ASP::IsDriveByWeapon(26u) && ASP::IsDriveByWeapon(27u), "asp.driveby_valid");
    Check(!ASP::IsDriveByWeapon(14u) && !ASP::IsDriveByWeapon(16u) && !ASP::IsDriveByWeapon(18u) &&
          !ASP::IsDriveByWeapon(3u), "asp.driveby_reject");

    // Shot latch + wraparound
    Check(!ASP::IsShotLatched(0u, 1000u), "asp.latch_zero");
    Check(ASP::IsShotLatched(1000u, 1200u), "asp.latch_active");
    Check(!ASP::IsShotLatched(1000u, 1320u), "asp.latch_expired");
    Check(ASP::IsShotLatched(0xFFFFFF80u, 0x00000040u), "asp.latch_wrap");

    // DesiredMode
    Check(ASP::DesiredMode(false, true, false, 7u) == ASP::Mode::Aim, "asp.mode_aim");
    Check(ASP::DesiredMode(false, true, true, 7u) == ASP::Mode::Shoot, "asp.mode_shoot");
    Check(ASP::DesiredMode(false, true, true, 3u) == ASP::Mode::Idle, "asp.mode_melee_idle");
    Check(ASP::DesiredMode(true, true, false, 13u) == ASP::Mode::DriveByAim, "asp.mode_db_aim");
    Check(ASP::DesiredMode(true, true, true, 13u) == ASP::Mode::DriveByShoot, "asp.mode_db_shoot");
    Check(ASP::DesiredMode(true, true, true, 14u) == ASP::Mode::Idle, "asp.mode_db_rifle_idle");

    // Direction shift detection
    Check(!ASP::AimDirectionShifted(0, 0, 0, 0, 20, 0, 2, 20, 0), "asp.dir_small");
    Check(ASP::AimDirectionShifted(0, 0, 0, 0, 20, 0, 10, 20, 0), "asp.dir_large");
    Check(ASP::AimDirectionShifted(0, 0, 0, 0, 0.1f, 0, 0, 20, 0), "asp.dir_degen");

    // Decide transitions & throttling (no task-spam restarts!)
    Check(ASP::Decide(ASP::Mode::Idle, ASP::Mode::Aim, true, 0u, 1000u, false) == ASP::Action::IssueAim, "asp.dec_idle_aim");
    Check(ASP::Decide(ASP::Mode::Aim, ASP::Mode::Aim, false, 1000u, 1100u, false) == ASP::Action::Keep, "asp.dec_aim_keep");
    Check(ASP::Decide(ASP::Mode::Aim, ASP::Mode::Aim, false, 1000u, 1200u, true) == ASP::Action::Keep, "asp.dec_aim_turn_throttle");
    Check(ASP::Decide(ASP::Mode::Aim, ASP::Mode::Aim, false, 1000u, 1500u, true) == ASP::Action::IssueAim, "asp.dec_aim_turn_fire");
    Check(ASP::Decide(ASP::Mode::Aim, ASP::Mode::Aim, false, 1000u, 2750u, false) == ASP::Action::IssueAim, "asp.dec_aim_refresh");
    Check(ASP::Decide(ASP::Mode::Aim, ASP::Mode::Aim, true, 1000u, 1100u, false) == ASP::Action::IssueAim, "asp.dec_aim_finished");
    Check(ASP::Decide(ASP::Mode::Aim, ASP::Mode::Shoot, false, 1000u, 1050u, false) == ASP::Action::IssueShoot, "asp.dec_aim_to_shoot");
    Check(ASP::Decide(ASP::Mode::Shoot, ASP::Mode::Idle, false, 1050u, 1200u, false) == ASP::Action::ClearToIdle, "asp.dec_shoot_to_idle");
    Check(ASP::Decide(ASP::Mode::Idle, ASP::Mode::Idle, true, 0u, 1200u, false) == ASP::Action::Keep, "asp.dec_idle_keep");
    Check(ASP::Decide(ASP::Mode::DriveByShoot, ASP::Mode::DriveByShoot, false, 1000u, 1850u, false) == ASP::Action::IssueDriveByShoot, "asp.dec_db_refresh");
    Check(ASP::Decide(ASP::Mode::DriveByAim, ASP::Mode::Idle, false, 1000u, 1200u, false) == ASP::Action::ClearToIdle, "asp.dec_db_clear");

    // Critical GTAIV.exe 1.2.0.59 invariants
    Check(ASP::kShootModeFullAuto == 5u, "asp.shoot_mode_5");
    Check(ASP::kDriveByFireRateAim >= 1u && ASP::kDriveByFireRateShot == 100u, "asp.db_rate_nonzero");

    // SanitizeAimPoint
    float ax = 0.0f, ay = 0.0f, az = 0.0f;
    Check(!ASP::SanitizeAimPoint(100.0f, 200.0f, 15.0f, 0.0f, ax, ay, az), "asp.san_zero");
    CheckNear(ax, 100.0f, "asp.san_proj_x", 0.05f);
    CheckNear(ay, 225.0f, "asp.san_proj_y", 0.05f);
    CheckNear(az, 15.45f, "asp.san_proj_z", 0.05f);
    ax = 130.0f; ay = 240.0f; az = 18.0f;
    Check(ASP::SanitizeAimPoint(100.0f, 200.0f, 15.0f, 0.0f, ax, ay, az), "asp.san_valid_keep");
}

static void TestRemoteRosterPolicy() {
    using RRP = gciv::policy::RemoteRosterPolicy;
    using Act = RRP::StaleAction;

    // Authoritative host resolution
    Check(RRP::ResolveIsHost(3u, 3u, false), "rrp.auth_overrides_false");
    Check(!RRP::ResolveIsHost(4u, 3u, true), "rrp.auth_overrides_true");
    Check(!RRP::ResolveIsHost(3u, 5u, true) && RRP::ResolveIsHost(5u, 5u, false),
          "rrp.lateJoinCannotReplaceAuthoritativeHost");
    Check(RRP::ResolveIsHost(3u, 0u, true), "rrp.fallback_current_true");
    Check(!RRP::ResolveIsHost(3u, 0u, false), "rrp.fallback_current_false");
    Check(!RRP::ResolveIsHost(0u, 0u, true), "rrp.zero_id_false");

    // Stale action: exact Tony VLAD3 29,964ms fade regression — Host is NEVER evicted!
    Check(RRP::DecideStaleAction(false, true, true, 1000u, 30964u) == Act::DespawnVisualsOnly, "rrp.host_30s_no_evict");
    Check(RRP::DecideStaleAction(false, true, true, 1000u, 121000u) == Act::DespawnVisualsOnly, "rrp.host_120s_no_evict");
    Check(RRP::DecideStaleAction(false, true, true, 1000u, 25000u) == Act::Keep, "rrp.host_24s_keep");
    // Non-host ghost eviction (>60s)
    Check(RRP::DecideStaleAction(false, true, false, 1000u, 25999u) == Act::Keep, "rrp.peer_24999_keep");
    Check(RRP::DecideStaleAction(false, true, false, 1000u, 26001u) == Act::DespawnVisualsOnly, "rrp.peer_25001_despawn");
    Check(RRP::DecideStaleAction(false, true, false, 1000u, 60999u) == Act::DespawnVisualsOnly, "rrp.peer_59999_despawn");
    Check(RRP::DecideStaleAction(false, true, false, 1000u, 61001u) == Act::EvictEntry, "rrp.peer_60001_evict");
    // Cutscene or !hasState always Keep
    Check(RRP::DecideStaleAction(true, true, false, 1000u, 999999u) == Act::Keep, "rrp.cutscene_keep");
    Check(RRP::DecideStaleAction(false, false, false, 1000u, 999999u) == Act::Keep, "rrp.nostate_keep");
    // 32-bit wraparound
    Check(RRP::DecideStaleAction(false, true, true, 0xFFFFFF00u, 0x00000100u) == Act::Keep, "rrp.wrap_keep");
    Check(RRP::DecideStaleAction(false, true, true, 0xFFFFFF00u, 0x00007000u) == Act::DespawnVisualsOnly, "rrp.wrap_despawn");

    // SelectHostPlayerId
    Check(RRP::SelectHostPlayerId(3u, true, 0u, false, 3u) == 3u, "rrp.select_auth_even_unflagged");
    Check(RRP::SelectHostPlayerId(3u, true, 3u, true, 4u) == 0u, "rrp.select_local_is_host");
    Check(RRP::SelectHostPlayerId(0u, false, 3u, false, 3u) == 3u, "rrp.select_flagged_fallback");
    Check(RRP::SelectHostPlayerId(0u, false, 0u, false, 3u) == 3u, "rrp.select_sole_remote_fallback");
    Check(RRP::SelectHostPlayerId(3u, false, 0u, false, 4u) == 0u, "rrp.select_auth_missing_no_wrong_peer");
}

void TestLocalGameplaySafetyPolicy() {
    using LGS = gciv::policy::LocalGameplaySafetyPolicy;
    // Exact fresh-game intro / black-screen CDrawPlayerDC (0x008DBF46) regression
    Check(LGS::CanSwapLocalPlayerModel(true, false, false, false, false, true, true), "lgs.all_safe_allows");
    Check(!LGS::CanSwapLocalPlayerModel(false, false, false, false, false, true, true), "lgs.no_ped_blocks");
    Check(!LGS::CanSwapLocalPlayerModel(true, true, false, false, false, true, true), "lgs.dead_blocks");
    Check(!LGS::CanSwapLocalPlayerModel(true, false, true, false, false, true, true), "lgs.in_car_blocks");
    Check(!LGS::CanSwapLocalPlayerModel(true, false, false, true, false, true, true), "lgs.cutscene_blocks");
    Check(!LGS::CanSwapLocalPlayerModel(true, false, false, false, true, true, true), "lgs.loadscreen_blocks");
    Check(!LGS::CanSwapLocalPlayerModel(true, false, false, false, false, false, true), "lgs.faded_out_blocks");
    Check(!LGS::CanSwapLocalPlayerModel(true, false, false, false, false, true, false), "lgs.no_ctrl_blocks");

    Check(LGS::ShouldPausePartnerWorldSync(true, true, false), "lgs.cutscene_pauses_when_faded_in");
    Check(LGS::ShouldPausePartnerWorldSync(false, false, false), "lgs.faded_out_pauses");
    Check(!LGS::ShouldPausePartnerWorldSync(false, false, true), "lgs.fade_regroup_not_paused");
    Check(LGS::ShouldPausePartnerWorldSync(true, false, true), "lgs.cutscene_pauses_during_regroup");
    Check(!LGS::ShouldPausePartnerWorldSync(false, true, false), "lgs.normal_gameplay_not_paused");

    // Exact 0xFEE13299 GET_CHAR_IN_CAR_PASSENGER_SEAT empty-seat negative handle regression
    Check(!LGS::IsPoolHandleInBounds(static_cast<int32_t>(0xFEE13299u), 150), "lgs.reject_neg_wrapped_handle");
    Check(!LGS::IsPoolHandleInBounds(0, 150), "lgs.reject_zero_handle");
    Check(!LGS::IsPoolHandleInBounds(-1, 150), "lgs.reject_minus_one");
    Check(!LGS::IsPoolHandleInBounds((150 << 8) | 0x01, 150), "lgs.reject_idx_eq_count");
    Check(!LGS::IsPoolHandleInBounds((10 << 8) | 0x80, 150), "lgs.reject_free_slot_bit");
    Check(LGS::IsPoolHandleInBounds((10 << 8) | 0x05, 150), "lgs.accept_valid_handle");

    // IS_CHAR_IN_CAR receives a stale ped even when the paired vehicle is valid.
    const int32_t pedHandle = (10 << 8) | 0x05;
    Check(!LGS::PoolHandleGenerationMatches(pedHandle, 0x85), "lgs.carQuery.rejectFreedPedSlot");
    Check(!LGS::PoolHandleGenerationMatches(pedHandle, 0x06), "lgs.carQuery.rejectReusedPedSlot");
    Check(LGS::PoolHandleGenerationMatches(pedHandle, 0x05), "lgs.carQuery.allowCurrentPedSlot");
}

} // namespace

int main() {
    gciv::tests::TestDeferredGameplayPackets(Check);
    gciv::tests::TestPlayerStateSequence(Check);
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
    TestWeaponSyncPolicy();
    TestPedVerticalAndBlipPolicies();
    TestDriverSeatArbitrationPolicy();
    TestHotReloadRidePolicy();
    TestRideRoleHandoffPolicy();
    TestVehicleOverrideLifecyclePolicy();
    TestConversationAssembly();
    TestPassengerEntryPolicy();
    TestVehiclePedSeatPolicy();
    TestAimShootAnimPolicy();
    gciv::tests::TestHostRoleAuthority(Check);
    gciv::tests::TestScriptedCameraPolicy(Check);
    TestRemoteRosterPolicy();
    gciv::tests::TestRemoteAvatarStreamingPolicy(Check);
    TestLocalGameplaySafetyPolicy();
    TestWardrobeCodec();
    TestMissionPedOutfit();
    TestInterruptedPacedDialogue();
    TestVehicleWheelDrivePolicy();
    TestBowlingSync();
    TestScriptObjectSyncPolicy();
    TestVehicleVisualPolicy();
    TestRemoteAnimPolicy();
    TestPedCombatPolicy();
    TestMissionSeatPolicy();
    TestLocalMissionStartPolicy();
    TestCutsceneStagePolicy();
    TestCutsceneRoomPolicy();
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
