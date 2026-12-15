#pragma once

#include "sync_policies.hpp"

namespace gciv::policy {

struct RemoteProtagonistPolicy {
    static constexpr int kSlot = 1;
    static constexpr uint32_t kPlayer = 0x6F0783F5u;

    static bool Eligible(bool enabled, bool localHost, uint32_t host, uint32_t peer,
                         uint32_t model, int localEpisode, int remoteEpisode) {
        return enabled && !localHost && host && host == peer && model == kPlayer &&
               localEpisode >= 0 && localEpisode <= 2 && localEpisode == remoteEpisode;
    }

    // A CE player made with the remote flags has no group object. The engine
    // faults (null group, rig-confirmed at 0xB4B852) once it is seated in a car,
    // so the real protagonist stands in only while the Host is on foot.
    static bool HostOnFoot(uint32_t flags) { return (flags & PF_IN_VEHICLE) == 0; }

    // Only the game can construct a player. No failure, including a streaming
    // timeout or a full ped pool, may route the player hash through CREATE_CHAR.
    static bool CanCreateNpc(uint32_t model) { return model && model != kPlayer; }

    using Slots = std::array<uintptr_t, 32>;
    enum class SlotAction { Reject, Create, Reuse };

    static SlotAction SelectSlot(const Slots& slots, bool havePed, bool parked, uintptr_t savedInfo,
                                 int savedEpisode, int episode) {
        if (!slots[0] || std::any_of(slots.begin() + 2, slots.end(), [](uintptr_t p) { return p != 0; }))
            return SlotAction::Reject;
        if (!slots[kSlot]) return havePed ? SlotAction::Reject : SlotAction::Create;
        if (havePed && parked && slots[kSlot] != slots[0] && slots[kSlot] == savedInfo &&
            savedEpisode == episode) return SlotAction::Reuse;
        return SlotAction::Reject;
    }

    static bool Independent(int localIndex, int returnedIndex, int before, int after,
                            int remote, uintptr_t localInfo, uintptr_t remoteInfo) {
        return localIndex == 0 && returnedIndex == kSlot && before > 0 && before == after &&
               remote > 0 && remote != before && localInfo && remoteInfo && localInfo != remoteInfo;
    }

    // Mirror the three CE ped factory branches which force local/replay creation.
    static bool UsesRequestedSlot(int replay, int replayIndex, int mode) {
        return replay != 1 && replayIndex == -1 && mode != 0x12;
    }

    // The CE input task needs a valid pad even with control disabled. Only
    // change the newly constructed, independently verified remote player.
    static bool CanBindPad(uintptr_t local, uintptr_t remote, uintptr_t localType, uintptr_t remoteType,
                           uint16_t flags, bool localControl, bool remoteControl) {
        return local && remote && local != remote && localType && localType == remoteType &&
               flags == 0x0101 && localControl && !remoteControl;
    }

    static bool ValidVariation(uint32_t draw, uint32_t tex, uint32_t draws, uint32_t textures) {
        return draw < draws && tex < (textures ? textures : 1u);
    }
};

// Old clients read the first 44 hex digits and ignore the optional episode tag.
// Reject stale or misdirected packets before updating either gameplay or cutscenes.
struct HostWardrobe {
    uint8_t draw[WardrobeCodec::kCompCount]{};
    uint8_t tex[WardrobeCodec::kCompCount]{};
    uint32_t version = 0;
    uint32_t owner = 0;
    int episode = -1;

    bool Receive(const char* hex, uint32_t sender, uint32_t host, uint32_t since,
                 uint32_t seq, int localEpisode) {
        if (!sender || sender != host || TimeDiffMs(seq, since) <= 0 ||
            localEpisode < 0 || localEpisode > 2) return false;
        HostWardrobe next;
        if (!WardrobeCodec::DecodeHex(hex, next.draw, next.tex)) return false;
        const char* tag = hex + WardrobeCodec::kHexLen;
        if (*tag && (tag[0] != ':' || tag[1] != '0' + localEpisode || tag[2])) return false;
        if (owner == sender && TimeDiffMs(seq, sequence_) <= 0) return false;
        if (owner == sender && episode == localEpisode && !std::memcmp(draw, next.draw, sizeof(draw)) &&
            !std::memcmp(tex, next.tex, sizeof(tex))) {
            sequence_ = seq;
            return true;
        }
        next.owner = sender;
        next.episode = localEpisode;
        next.sequence_ = seq;
        next.version = version + 1u;
        if (!next.version) next.version = 1;
        *this = next;
        return true;
    }

    bool Pending(uint32_t host, int ep, uint32_t applied) const {
        return host && owner == host && episode == ep && version && version != applied;
    }

private:
    uint32_t sequence_ = 0;
};

} // namespace gciv::policy
