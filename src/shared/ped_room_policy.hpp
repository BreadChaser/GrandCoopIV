#pragma once

#include <cstddef>

namespace gciv::policy {

// The game holds 120 peds. Its scripts do not check whether a new one was created: with the pool full,
// the cabaret at the start of faustin3 crashed the Host. After a warp or a mission's jump the passers-by
// of the old place still fill it, so far ones are removed until there is room again.
struct PedRoomPolicy {
    static constexpr size_t kCrowded = 80;   // start here
    static constexpr size_t kRoomy = 60;     // and go on down to this
    static constexpr float  kFarM = 60.0f;   // from every player
    static constexpr float  kFarSeenM = 150.0f; // while on this player's screen
    static constexpr int    kPerPass = 40;    // a new place fills within half a second, then loading blocks the game for many

    // Nobody could go: look again after a while, or at once when it got more crowded.
    static constexpr unsigned kRetryMs = 1000;
    static constexpr bool Again(unsigned sinceEmptyPassMs, size_t peds, size_t pedsThen) {
        return sinceEmptyPassMs >= kRetryMs || peds >= pedsThen + 5;
    }

    static constexpr bool Start(size_t peds, bool running) { return peds >= kCrowded || (running && peds > kRoomy); }

    // busy: fighting, getting into a car, police on duty, or following a player.
    static constexpr bool CanGo(bool ambient, bool seated, bool reserved, bool busy, bool onScreen, float nearestPlayerM) {
        return ambient && !seated && !reserved && !busy && nearestPlayerM >= (onScreen ? kFarSeenM : kFarM);
    }
};

} // namespace gciv::policy
