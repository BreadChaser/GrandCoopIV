#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace gciv::policy {

// GTA IV only draws an interior once it is active and the ped is bound to one of its rooms.
// Walking in through a door does both; a teleport (F11 regroup, mission warp, cutscene end,
// a far correction of a remote copy) does neither, and the player saw a missing interior.
// Each player announces its room key ("@SYS:ROOM:XXXXXXXX", 0 = outdoors); the other screen
// binds the copy, and repairs its own player after a teleport, from that key.
struct RoomSharePolicy {
    static constexpr uint32_t kStableMs = 300;     // announce a room only once it settled
    static constexpr uint32_t kResendMs = 5000;    // indoors, repeat for late joiners and reloads
    static constexpr uint32_t kRepairAfterMs = 1000; // own ped unbound inside an interior this long
    static constexpr uint32_t kRepairEveryMs = 3000;
    static constexpr float kCopyNearM = 3.0f;      // the copy must actually stand at the player
    static constexpr float kTeammateNearM = 15.0f; // a teammate's room may repair ours within this

    static int Format(char* out, size_t size, uint32_t key) { return std::snprintf(out, size, "ROOM:%08X", key); }

    static bool Parse(const char* sys, uint32_t& key) {
        if (!sys || std::strncmp(sys, "ROOM:", 5) != 0) return false;
        unsigned k = 0;
        char extra = 0;
        if (std::sscanf(sys + 5, "%8X%c", &k, &extra) != 1) return false;
        key = k;
        return true;
    }

    struct Sender {
        uint32_t sent = 0xFFFFFFFFu, pending = 0xFFFFFFFFu, since = 0, lastSendMs = 0;
        bool Update(uint32_t key, uint32_t nowMs) {
            const uint32_t now = nowMs ? nowMs : 1u;
            if (key != pending) { pending = key; since = now; }
            const bool settled = now - since >= kStableMs;
            const bool changed = settled && key != sent;
            const bool resend = key != 0 && key == sent && now - lastSendMs >= kResendMs;
            if (!changed && !resend) return false;
            sent = key;
            lastSendMs = now;
            return true;
        }
    };

    enum class CopyAction { Keep, Bind, Clear };
    static CopyAction ForCopy(uint32_t copyKey, uint32_t announced, float copyToPlayerM, uint32_t interiorAtCopy) {
        if (announced) {
            return copyKey != announced && copyToPlayerM <= kCopyNearM && interiorAtCopy ? CopyAction::Bind
                                                                                          : CopyAction::Keep;
        }
        return copyKey && !interiorAtCopy ? CopyAction::Clear : CopyAction::Keep;
    }

    // Own player: inside an interior's bounds but bound to no room for a while, next to a teammate
    // who is in a room of the same interior.
    static bool ShouldRepairOwn(uint32_t interiorAtMe, uint32_t myInterior, uint32_t unboundSinceMs,
                                uint32_t lastRepairMs, uint32_t nowMs, uint32_t teammateKey,
                                uint32_t interiorAtTeammate, float teammateDistM) {
        return interiorAtMe && !myInterior && unboundSinceMs && nowMs - unboundSinceMs >= kRepairAfterMs &&
               (!lastRepairMs || nowMs - lastRepairMs >= kRepairEveryMs) && teammateKey &&
               interiorAtTeammate == interiorAtMe && teammateDistM <= kTeammateNearM;
    }
};

} // namespace gciv::policy
