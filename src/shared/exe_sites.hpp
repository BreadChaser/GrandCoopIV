#pragma once

#include <cstddef>
#include <cstdint>

namespace gciv::exe_sites {

// Code addresses (image RVAs, base 0x00400000) that the client patches directly. They differ
// between the two supported Complete Edition builds; data addresses (g_TheText, the scripted
// conversation, the script thread and stack tables) are the same in both. Every user still
// checks the bytes at the address, so a wrong build only leaves that feature off.
struct Build {
    const char* version;
    uint32_t damageCheck;     // CPhysical damage eligibility (friendly fire filter)
    uint32_t addExplosion;    // CExplosion::AddExplosion
    uint32_t missionNative;   // CAN_PLAYER_START_MISSION handler
    uint32_t missionCheck;    // the game check it calls
    uint32_t convDeadline;    // conversation line-deadline compare
};

inline constexpr Build kBuilds[] = {
    {"1.2.0.59", 0x724300u, 0x666DA0u, 0x7B1B70u, 0x7B3110u, 0x5A7C0Eu},
    {"1.2.0.43", 0x723BF0u, 0x6666D0u, 0x7B1410u, 0x7B29B0u, 0x5A772Eu},
};
inline constexpr size_t kBuildCount = sizeof(kBuilds) / sizeof(kBuilds[0]);

// First build whose site the caller accepts (signature or an earlier hook found there), or null.
template <typename Accept>
const Build* FirstAccepted(Accept accept) {
    for (const Build& build : kBuilds) {
        if (accept(build)) return &build;
    }
    return nullptr;
}

} // namespace gciv::exe_sites
