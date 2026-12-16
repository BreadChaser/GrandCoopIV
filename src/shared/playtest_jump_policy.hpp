#pragma once

#include "mission_blip_policy.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gciv::policy {

// Playtest-only: which blips Ctrl+F12 jumps between, and in what order.
struct PlaytestJumpPolicy {
    struct Target {
        uint32_t sprite;
        float x, y, z;
    };

    static constexpr bool IsTarget(uint32_t sprite, bool inMission) {
        return MissionBlipPolicy::IsContact(sprite) || MissionBlipPolicy::IsMissionObjective(sprite, inMission);
    }

    // Objectives first, then contacts; ties by position so the order is stable between presses.
    static void Sort(std::vector<Target>& targets) {
        std::sort(targets.begin(), targets.end(), [](const Target& a, const Target& b) {
            const bool ca = MissionBlipPolicy::IsContact(a.sprite);
            const bool cb = MissionBlipPolicy::IsContact(b.sprite);
            if (ca != cb) return !ca;
            if (a.sprite != b.sprite) return a.sprite < b.sprite;
            if (a.x != b.x) return a.x < b.x;
            return a.y < b.y;
        });
    }

    // After a jump the Ctrl of the chord can leave the Host crouched, and the warp can leave him
    // frozen or without control. Keep restoring his stance from the warp until this long after landing.
    static constexpr uint32_t kSettleMs = 2500;

    // Stamp that opens the settle window now (never 0, which means "no landing").
    static uint32_t SettleStart(uint32_t nowMs) { return nowMs ? nowMs : 1u; }

    // A press that finds nothing to jump to still ran with Ctrl held, so the Host may be crouched:
    // only his stance is restored then. Control and freeze are touched after a real jump only.
    static constexpr bool RestoresControl(bool jumped) { return jumped; }

    static bool InSettleWindow(uint32_t pendingStartMs, uint32_t landedMs, uint32_t nowMs) {
        if (pendingStartMs != 0) return true;
        return landedMs != 0 && nowMs - landedMs <= kSettleMs;
    }

    static size_t NextIndex(size_t pressCount, size_t targetCount) {
        return targetCount == 0 ? 0 : pressCount % targetCount;
    }
};

} // namespace gciv::policy
