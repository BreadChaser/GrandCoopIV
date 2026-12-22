#pragma once

#include "protocol.hpp"
#include <cstddef>
#include <string_view>

namespace gciv::reload {

// All extensions fit protocol v1. An old server never advertises Support,
// so the outgoing client uses an ordinary disconnect in that case.
constexpr uint16_t Support = 1u << 1; // Welcome.reserved
constexpr uint16_t Resumed = 1u << 2; // Welcome.reserved, this connection only
constexpr uint16_t Snapshot = 1u;     // PlayerJoin.reserved, silent roster rebuild
constexpr uint32_t GraceMs = 5000;
constexpr char Reason[32] = "GCIV:hot-reload:1";

inline bool IsReload(const uint8_t* data, size_t len) {
    return len == sizeof(Reason) && std::memcmp(data, Reason, len) == 0;
}

inline void Mark(HelloPayload& hello) {
    hello.reserved[0] = 'R';
    hello.reserved[1] = 'L';
    hello.reserved[2] = 1;
}

inline bool Marked(const HelloPayload& hello) {
    return hello.reserved[0] == 'R' && hello.reserved[1] == 'L' && hello.reserved[2] == 1;
}

// The new DLL continues the previous sequence stream. The next sequence
// ties Hello to one specific disconnect, even behind a shared NAT. It is a
// correlation check, not authentication. Only a flagged disconnect opens it.
struct Window {
    uint64_t until = 0;
    uint32_t helloSeq = 0;

    void Begin(uint64_t now, uint32_t disconnectSeq) {
        until = now + GraceMs;
        helloSeq = disconnectSeq + 1u;
    }

    bool Matches(uint64_t now, uint32_t seq, uint32_t oldIp, uint32_t ip,
                 std::string_view oldName, std::string_view name) const {
        return now < until && seq == helloSeq && ip == oldIp && !name.empty() && name == oldName;
    }
};

// A simultaneous reload must not unload mission interiors on the Partner
// or forget which removals the Host will need to relay. Bounded plain data
// only, since the old DLL and its allocator disappear during the swap.
struct Interiors {
    bool host = false;
    uint32_t count = 0;
    char names[64][64]{};

    bool Add(std::string_view name) {
        if (count == 64 || name.empty() || name.size() >= sizeof(names[0])) return false;
        std::memcpy(names[count], name.data(), name.size());
        names[count++][name.size()] = 0;
        return true;
    }
};

// An update waits for a scene, a script camera and every regroup, also one that waits for the Partner's body:
// the reload would forget it and leave him where the scene ended.
inline constexpr bool CanSwap(bool cutscene, bool regrouping, bool regroupHeld, bool scriptedCamera) {
    return !cutscene && !regrouping && !regroupHeld && !scriptedCamera;
}

inline bool KeepDuringReload(MsgType type) {
    // Welcome and the new roster supersede these. The world and active
    // cutscene have their own snapshots. Never replay a stale STOP/regroup.
    return type != MsgType::Welcome && type != MsgType::PlayerJoin && type != MsgType::PlayerLeave &&
           type != MsgType::RoleUpdate && type != MsgType::CutsceneEvent && type != MsgType::CharProfileData;
}

} // namespace gciv::reload
