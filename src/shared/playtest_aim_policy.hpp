#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "sync_policies.hpp"

namespace gciv::policy {

// Playtest-only: which ped Ctrl+F4 shoots, and which way to face. Peds roughly in front of the
// player win; if none are in front, the nearest ped in range is used.
struct PlaytestAimPolicy {
    struct Candidate {
        int32_t handle;
        float x, y, z;
        bool replica = false; // Partner: a synced copy of a Host ped (kills go through the sync path)
        bool fighting = false; // in combat: actively fighting somebody (an enemy of the players)
        bool marked = false;   // a mission objective blip sits on him: the script wants him dead
    };

    // What the rig knows about a ped before it may be shot. A friendly is never a target: anyone in
    // the player's group (the story buddy, e.g. Little Jacob, while he follows the player) or a
    // known story-buddy model. The game offers no "is this ped hostile to me" query, and an idle
    // scripted ped is not necessarily a friend (Little Jacob's drug dealers are unarmed runners
    // that are often not "in combat"), so nothing else is excluded; fighting peds are preferred.
    struct PedFacts {
        bool inPlayerGroup = false;
        bool buddyModel = false;
        bool police = false;   // shooting one brings more; never what a mission test wants
        bool inCombat = false; // fighting now or recently (see FoughtRecently)
    };
    // Enemies take cover and lose sight, so "in combat" flickers: a ped that fought within this
    // window still counts as fighting (an idle story buddy never fought the players' enemies' side).
    static constexpr uint32_t kRecentCombatMs = 30000;
    static bool FoughtRecently(uint32_t lastCombatMs, uint32_t nowMs) {
        return lastCombatMs != 0 && nowMs - lastCombatMs < kRecentCombatMs;
    }
    static bool IsFriendly(const PedFacts& f) { return f.inPlayerGroup || f.buddyModel; }

    static constexpr float kMaxDist = 40.0f;
    static constexpr float kFrontDot = 0.5f; // within ~60 degrees of the facing direction

    // GTA heading (degrees, 0 = +Y, counter-clockwise) to face from (fx,fy) toward (tx,ty).
    static float HeadingTo(float fx, float fy, float tx, float ty) {
        const float rad = std::atan2(-(tx - fx), ty - fy);
        float deg = rad * 57.29577951f;
        if (deg < 0.0f) deg += 360.0f;
        return deg;
    }

    // Index of the chosen candidate, or -1 when nobody is within kMaxDist. Synced replicas in
    // range always beat local ambient peds (those are not shared with the other player).
    // Peds marked by an objective blip come before all others.
    // Peds already fighting beat idle ones, whatever their distance (within kMaxDist).
    static int Choose(float px, float py, float pz, float headingDeg, const std::vector<Candidate>& peds) {
        std::vector<Candidate> marked;
        std::vector<int> index;
        for (size_t i = 0; i < peds.size(); ++i) {
            if (!peds[i].marked) continue;
            marked.push_back(peds[i]);
            index.push_back(static_cast<int>(i));
        }
        const int target = ChooseWhere(px, py, pz, headingDeg, marked, false, false);
        if (target >= 0) return index[static_cast<size_t>(target)];
        for (int pass = 0; pass < 2; ++pass) {
            const bool fightingOnly = pass == 0;
            int r = ChooseWhere(px, py, pz, headingDeg, peds, true, fightingOnly);
            if (r < 0) r = ChooseWhere(px, py, pz, headingDeg, peds, false, fightingOnly);
            if (r >= 0) return r;
        }
        return -1;
    }

    // Delay between the shot and the result log line.
    static constexpr uint32_t kResultDelayMs = 600;
    static bool ResultDue(uint32_t shotMs, uint32_t nowMs) { return nowMs - shotMs >= kResultDelayMs; }

    // Burst: one bullet takes 20 of an enemy's 200, so shots go on kShotGapMs apart until he is dead
    // or kMaxShots are fired; a burst whose first kMissShots do nothing stops.
    // ResultDue counts from the last shot.
    static constexpr int kMissShots = 3; // nothing hit so far: something is in the way, stop
    static constexpr int kMaxShots = 12;
    static constexpr uint32_t kShotGapMs = 250;
    static bool NeedsAnotherShot(int fired, uint32_t hpBefore, uint32_t hpNow, bool gone, uint32_t lastShotMs, uint32_t nowMs) {
        if (gone || fired >= kMaxShots || (fired >= kMissShots && hpNow >= hpBefore)) return false;
        return nowMs - lastShotMs >= kShotGapMs;
    }

    // The burst is fired with an SMG: in the rig FIRE_PED_WEAPON with the pistol the Host starts
    // with (and with melee / thrown weapons) did 0 damage, the SMG always hurts.
    static constexpr uint32_t kSmgSlot = 4;
    static bool NeedsGun(uint32_t weapon, uint32_t ammo) {
        return weapon == 0 || ammo == 0 || WeaponSyncPolicy::SlotForWeapon(weapon) != kSmgSlot;
    }

    // A ped sitting in a car is shielded by the glass and body: shots from the street do no damage,
    // so it is not a target. A ped that took a whole burst unhurt (invincible actor, cover in the
    // way) is set aside so the next press picks somebody else.
    static bool Targetable(bool sittingInCar, const PedFacts& facts) { return !sittingInCar && !facts.police && !IsFriendly(facts); }
    static constexpr uint32_t kSetAsideMs = 60000;
    static bool BurstWasUseless(int fired, uint32_t hpBefore, uint32_t hpAfter, bool gone) {
        return !gone && fired >= kMissShots && hpAfter >= hpBefore;
    }

    // Arena: how many enemies one press adds, given how many are still alive.
    static constexpr size_t kArenaBatch = 3, kArenaMax = 6;
    static size_t ArenaToSpawn(size_t alive) { return alive >= kArenaMax ? 0 : std::min(kArenaBatch, kArenaMax - alive); }

    // Offset of enemy i of n around the Host: spread evenly, 15-20 m out. `turn` rotates the ring
    // between presses so a second batch does not stack on the first.
    static void ArenaOffset(size_t i, size_t n, size_t turn, float* dx, float* dy) {
        const float ang = (6.2831853f * static_cast<float>(i) / static_cast<float>(n ? n : 1)) + 0.9f * static_cast<float>(turn);
        const float r = 15.0f + 2.5f * static_cast<float>(i % 3);
        *dx = std::cos(ang) * r;
        *dy = std::sin(ang) * r;
    }

private:
    static int ChooseWhere(float px, float py, float pz, float headingDeg, const std::vector<Candidate>& peds, bool replicaOnly, bool fightingOnly) {
        const float rad = headingDeg * 0.01745329252f;
        const float fwdX = -std::sin(rad), fwdY = std::cos(rad);
        int bestFront = -1, bestAny = -1;
        float dFront = 0.0f, dAny = 0.0f;
        for (size_t i = 0; i < peds.size(); ++i) {
            if (replicaOnly && !peds[i].replica) continue;
            if (fightingOnly && !peds[i].fighting) continue;
            const float dx = peds[i].x - px, dy = peds[i].y - py, dz = peds[i].z - pz;
            const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d > kMaxDist) continue;
            if (bestAny < 0 || d < dAny) { bestAny = static_cast<int>(i); dAny = d; }
            const float flat = std::sqrt(dx * dx + dy * dy);
            const bool front = flat < 0.01f || (dx * fwdX + dy * fwdY) / flat >= kFrontDot;
            if (front && (bestFront < 0 || d < dFront)) { bestFront = static_cast<int>(i); dFront = d; }
        }
        return bestFront >= 0 ? bestFront : bestAny;
    }
};

// Edge detector for held playtest keys: fires exactly once per press, however long the key is
// held, as long as update() is fed the key state every tick (also while the chord is not down).
struct PlaytestKeyLatch {
    bool held[16] = {};
    bool Press(size_t slot, bool down) {
        if (slot >= 16) return false;
        const bool fire = down && !held[slot];
        held[slot] = down;
        return fire;
    }
};

} // namespace gciv::policy
