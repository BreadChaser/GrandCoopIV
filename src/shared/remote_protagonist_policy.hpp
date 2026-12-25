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

    // The factory needs a stable on-foot local player. A verified parked
    // player already has a controller and can return during a shared ride.
    static bool CanSpawnWhileSeated(bool localInCar, bool parked) {
        return !localInCar || parked;
    }

    // CE reserves a group per player. The setup routine removes any previous
    // info group and replaces any leader, so only give it an unused reservation.
    struct Member { uint32_t ped; int32_t networkId; };
    struct Group {
        uint32_t owner;
        Member members[8]; // seven followers, then the leader
        uint8_t padding[8];
        uint8_t type, index, flags;
        bool Reserved(uint32_t address, int slot) const {
            return address && owner == address && type == 2 && index == slot && (flags & 1);
        }
        bool NoFollowers() const {
            return std::all_of(std::begin(members), members + 7,
                               [](Member m) { return !m.ped && m.networkId < 0; });
        }
        bool Empty() const {
            return NoFollowers() && !members[7].ped && members[7].networkId < 0;
        }
    };
    static_assert(offsetof(Group, type) == 0x4c);

    static bool CanSetGroup(int infoGroup, int pedGroup, const Group& group, uint32_t address) {
        return infoGroup == -1 && pedGroup == 0xff && group.Reserved(address, kSlot) && group.Empty();
    }

    static bool LeadsGroup(int slot, int infoGroup, int pedGroup, uint32_t ped, const Group& group,
                           uint32_t address) {
        return ped && infoGroup == slot && pedGroup == slot && group.Reserved(address, slot) &&
               group.members[7].ped == ped;
    }

    // Only the game can construct a player. No failure, including a streaming
    // timeout or a full ped pool, may route the player hash through CREATE_CHAR.
    static bool CanCreateNpc(uint32_t model) { return model && model != kPlayer; }

    using Slots = std::array<uintptr_t, 32>;
    enum class SlotAction { Reject, Create, Reuse };

    // Loading a save makes the game throw our player away: the slot is empty and the ped is no longer its player.
    // That player can be forgotten and a new one made. A slot in other hands stays untouched.
    static bool Released(const Slots& slots, bool havePed, bool pedStillLinked) {
        return havePed && !slots[kSlot] && !pedStillLinked;
    }

    static SlotAction SelectSlot(const Slots& slots, bool havePed, bool parked, uintptr_t savedInfo,
                                 int savedEpisode, int episode) {
        if (!slots[0] || std::any_of(slots.begin() + 2, slots.end(), [](uintptr_t p) { return p != 0; }))
            return SlotAction::Reject;
        if (!slots[kSlot]) return havePed ? SlotAction::Reject : SlotAction::Create;
        if (havePed && parked && slots[kSlot] != slots[0] && slots[kSlot] == savedInfo &&
            savedEpisode == episode) return SlotAction::Reuse;
        return SlotAction::Reject;
    }

    // This identity stays published for the entire reservation. A loading
    // screen can prevent the departing payload from running any game natives.
    enum class Recovery { Wait, Discard, Verify };
    struct Reservation {
        unsigned long pid = 0;
        unsigned info = 0;
        int ped = 0, episode = -1;

        bool Parse(const char* text, unsigned long process) {
            char extra = 0;
            return text && std::sscanf(text, "%lu %u %d %d %c", &pid, &info, &ped, &episode, &extra) == 4 &&
                   pid == process && info && ped > 0 && episode >= 0 && episode <= 2;
        }
        Recovery Inspect(const Slots* slots, int liveEpisode) const {
            if (!slots || !(*slots)[0] || liveEpisode < 0 || liveEpisode > 2) return Recovery::Wait;
            // Even across an episode change an owned player needs parking.
            return (*slots)[kSlot] == info && (*slots)[0] != info ? Recovery::Verify : Recovery::Discard;
        }
        bool Matches(const Slots& slots, int local, int current) const {
            return slots[0] && slots[0] != info && slots[kSlot] == info &&
                   local > 0 && ped != local && ped == current;
        }
    };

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

    // Publish both halves together. CE can retire the player during a save
    // load or episode switch while the permanent loader stays mapped.
    struct PadBinding {
        int handle;
        uint32_t owner;

        bool DropStale(bool verified) {
            if (!handle || verified) return false;
            *this = {};
            return true;
        }
        bool Accepts(int ped, uintptr_t info) const {
            return !handle || (handle == ped && owner == info);
        }
    };

    // The loader keeps the original handle across payload swaps. A recycled
    // pool entry, a new owner or a local player must take CE's normal path.
    static bool RouteNeutralPad(uintptr_t caller, uintptr_t resolved, uintptr_t owner,
                                uintptr_t reserved, uintptr_t localInfo, uintptr_t slotInfo,
                                uintptr_t back, int index) {
        return caller && caller == resolved && reserved && owner == reserved &&
               localInfo != reserved && slotInfo == reserved && back == caller && index == kSlot;
    }

    // Some CE player tasks ask for the local pad during remote processing.
    // Only redirect that nested read on the thread updating our player.
    static bool RemoteTaskReadsLocal(bool processingRemote, uintptr_t callerInfo, uintptr_t localInfo) {
        return processingRemote && localInfo && callerInfo == localInfo;
    }

    static bool ValidVariation(uint32_t draw, uint32_t tex, uint32_t draws, uint32_t textures) {
        return draw < draws && tex < (textures ? textures : 1u);
    }
};

// Only observe nearby slot-1 playback during ordinary on-foot movement.
// A task request can succeed without CE ever advancing the player. Compare
// each pre-correction pose with the previous frame's *post*-correction pose
// so even repeated network warps cannot masquerade as walking.
class ProtagonistWalkWatch {
public:
    enum class Action { None, Wake, Fallback };
    struct Sample {
        bool moving = false;
        float beforeX = 0, beforeY = 0;
    };

    void Reset() { *this = {}; }

    // A straight-line task can keep steering into the same car or wall.
    // Only relocate on the single Wake attempt, outside idle tolerance.
    static bool NeedsReposition(float dx, float dy) {
        return std::hypot(dx, dy) > 0.65f;
    }

    // The retry can place the player after Observe. Keep the original
    // deadline and never count the correction as an animated step.
    void Rebase(float x, float y) {
        lastX_ = x;
        lastY_ = y;
    }

    Action Observe(uint32_t now, uint32_t received, const PlayerStatePayload& host,
                   Sample walk, float afterX, float afterY, float distance) {
        constexpr uint32_t interrupted = PF_IN_VEHICLE | PF_IN_CUTSCENE | PF_DEAD | PF_RAGDOLL |
            PF_JUMPING | PF_CLIMBING | PF_IN_COVER | PF_MELEE | PF_AIMING | PF_SHOOTING | PF_RELOADING;
        if (!walk.moving || (host.flags & interrupted) || distance > 60.0f || now - received > 350u) {
            Reset();
            return Action::None;
        }

        const float step = std::hypot(host.posX - hostX_, host.posY - hostY_);
        if (active_) {
            dx_ += walk.beforeX - lastX_;
            dy_ += walk.beforeY - lastY_;
        }
        // Discard gaps, Host warps, and genuine movement (allow slight jitter).
        // Do not join separate short walks across a stationary catch-up task.
        if (!active_ || now - lastTravelMs_ > 350u ||
            step > 5.0f || std::hypot(dx_, dy_) >= 0.25f) {
            Reset();
            active_ = true;
            since_ = lastTravelMs_ = now;
        } else {
            if (step > 0.01f) lastTravelMs_ = now;
            travel_ += step;
        }
        Rebase(afterX, afterY);
        hostX_ = host.posX;
        hostY_ = host.posY;

        // Require actual Host travel as well as a walk task. Never condemn
        // an idle player on a stale velocity or one bad correction.
        if (!retried_ && now - since_ >= 900u && travel_ >= 0.6f) {
            retried_ = true;
            retryMs_ = now;
            return Action::Wake;
        }
        if (retried_ && now - since_ > 2000u && now - retryMs_ >= 750u && travel_ >= 1.5f)
            return Action::Fallback;
        return Action::None;
    }

private:
    bool active_ = false, retried_ = false;
    uint32_t since_ = 0, lastTravelMs_ = 0, retryMs_ = 0;
    float hostX_ = 0, hostY_ = 0, travel_ = 0;
    float lastX_ = 0, lastY_ = 0, dx_ = 0, dy_ = 0;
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
