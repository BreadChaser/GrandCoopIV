#pragma once

#include <cmath>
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
    static constexpr float kTeammateNearM = 5.0f;  // a teammate's room may repair ours within this
    static constexpr float kTeammateFloorM = 2.0f; // and on the same floor
    static constexpr float kStaleMoveM = 25.0f;    // announced room is stale once its player moved this far
    static constexpr uint32_t kOutdoorsMs = 1000;  // "outdoors" is certain once it held this long
    static constexpr float kTeleportM = 8.0f;      // one-tick move that counts as a teleport
    static constexpr uint32_t kTeleportWindowMs = 8000; // repair only this long after one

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

    // A room last announced by a player, and where that player was then. After a teleport the old
    // key must not be used at the new place (it would hide the copy in another building's room).
    struct Announced {
        uint32_t key = 0, sinceMs = 0, clearSinceMs = 0;
        float x = 0, y = 0;
        void Set(uint32_t k, float px, float py, uint32_t nowMs) {
            if (!sinceMs || k != key) sinceMs = nowMs ? nowMs : 1u;
            key = k; x = px; y = py;
        }
        uint32_t RoomAt(float px, float py) const {
            return std::hypot(px - x, py - y) <= kStaleMoveM ? key : 0u;
        }
        bool Outdoors(uint32_t nowMs) const { return sinceMs && !key && nowMs - sinceMs >= kOutdoorsMs; }
        // A player who just teleported indoors is still announced as outdoors for a moment while the
        // game has already placed the copy: clear only when the wish to clear lasts.
        CopyAction Settle(CopyAction a, uint32_t nowMs) {
            if (a != CopyAction::Clear) { clearSinceMs = 0; return a; }
            if (!clearSinceMs) clearSinceMs = nowMs ? nowMs : 1u;
            return nowMs - clearSinceMs >= kOutdoorsMs ? a : CopyAction::Keep;
        }
    };

    // copyInterior: interior the copy is bound to (0 = none). Its room key alone says nothing:
    // outdoor peds can carry a non-zero key too.
    // room: the player's current room (0 = unknown or outdoors); outdoors: certainly outdoors.
    // Interior bounds reach onto the street, so being inside them does not mean being indoors.
    static CopyAction ForCopy(uint32_t copyKey, uint32_t copyInterior, uint32_t room, bool outdoors,
                              float copyToPlayerM, uint32_t interiorAtCopy) {
        if (copyToPlayerM > kCopyNearM) return CopyAction::Keep;
        if (room) return copyKey != room && interiorAtCopy ? CopyAction::Bind : CopyAction::Keep;
        return outdoors && copyInterior ? CopyAction::Clear : CopyAction::Keep;
    }

    // Own player: teleported moments ago, now inside an interior's bounds but bound to no room, right
    // beside a teammate who is in a room of that interior. Without a teleport the game's own doorways
    // do the work, and a player waiting on the street outside must be left alone.
    struct OwnState {
        uint32_t interiorAtMe = 0, myInterior = 0, unboundSinceMs = 0, lastRepairMs = 0, teleportMs = 0;
        bool missionPlacesMe = false; // the Host in a mission: its script puts him into the room itself
    };
    static bool ShouldRepairOwn(const OwnState& me, uint32_t nowMs, uint32_t teammateRoom,
                                uint32_t interiorAtTeammate, float teammateDistM, float heightDiffM) {
        return !me.missionPlacesMe && me.interiorAtMe && !me.myInterior &&
               me.teleportMs && nowMs - me.teleportMs <= kTeleportWindowMs &&
               me.unboundSinceMs && nowMs - me.unboundSinceMs >= kRepairAfterMs &&
               nowMs - me.teleportMs >= kRepairAfterMs &&
               (!me.lastRepairMs || nowMs - me.lastRepairMs >= kRepairEveryMs) && teammateRoom &&
               interiorAtTeammate == me.interiorAtMe && teammateDistM <= kTeammateNearM &&
               std::fabs(heightDiffM) <= kTeammateFloorM;
    }
};

} // namespace gciv::policy
