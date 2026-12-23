#pragma once

#include "sync_policies.hpp"

namespace gciv::policy {

// Damage belongs to a physical car. A new replica of the same network ID
// starts intact, and local collisions may change tyres between snapshots.
struct ReplicaParts {
    uint16_t applied = 0;
    uint32_t lastCheckMs = 0;

    template<class ReadTyre>
    uint16_t Observe(uint32_t now, uint16_t wanted, ReadTyre readTyre) {
        if (applied == wanted && now - lastCheckMs < 500u) return applied;
        lastCheckMs = now;
        uint16_t actual = applied & 0xf0u;
        for (int i = 0; i < VehicleDamageMask::kTyres; ++i) {
            if (readTyre(VehicleDamageMask::kWheelIndices[i]))
                actual |= VehicleDamageMask::kTyreBits[i];
        }
        applied = wanted;
        return actual;
    }
};

struct VehicleAuthority {
    enum class Action { Enter, TakeWheel, Drive, Release, Wait, Playback };
    bool seated = false;
    bool waiting = false;
    uint32_t source = 0;
    uint32_t stamp = 0;

    // A spectator can hear both the driver's own stream and the Host's
    // delayed replica. Prefer direct samples while that driver is still active.
    bool IsPlaybackEcho(uint32_t sender, uint32_t host, uint32_t owner, uint32_t ageMs) const {
        return sender == host && source && source != host && owner == source && ageMs < 200;
    }

    // Compare only stamps from the same sender.
    bool Receive(uint32_t sender, uint32_t timestamp) {
        if (source != 0 && source == sender && TimeDiffMs(timestamp, stamp) <= 0) return false;
        source = sender;
        stamp = timestamp;
        waiting = false;
        return true;
    }

    Action Step(bool driver, bool attemptingEntry) {
        if (driver) {
            const bool takeover = !seated;
            seated = true;
            return takeover ? Action::TakeWheel : Action::Drive;
        }
        if (seated) {
            seated = false;
            waiting = true;
            return Action::Release;
        }
        if (attemptingEntry) return Action::Enter;
        return waiting ? Action::Wait : Action::Playback;
    }

    template<class Vehicles>
    static uint32_t AllocateLocalId(uint32_t player, uint32_t& sequence, const Vehicles& vehicles) {
        // A hot reload resets the sequence while the Host may still stream older IDs.
        for (uint32_t i = 0; i < 0x10000u; ++i) {
            const uint32_t id = 0x80000000u | ((player & 0xffu) << 16) | (sequence++ & 0xffffu);
            if (!vehicles.count(id)) return id;
        }
        return 0;
    }

    static bool ApplyDamage(bool host, uint32_t owner, bool localDriver) {
        return !localDriver && (!host || owner != 0);
    }

    // Bits 0..9 remain the original VehicleFlags. Zero in the high six bits
    // means unknown (legacy sender, special health or destruction via VF_DEAD).
    // Encode 1..1000 HP in 63 buckets, keeping both endpoints exact.
    static constexpr uint16_t EncodeBody(uint32_t hp) {
        if (!hp || hp > 1000) return 0;
        return static_cast<uint16_t>((1u + ((hp - 1u) * 62u + 499u) / 999u) << 10);
    }

    static constexpr uint32_t DecodeBody(uint16_t flags) {
        const uint32_t code = flags >> 10;
        return code ? 1u + ((code - 1u) * 999u + 31u) / 62u : 0u;
    }

    // The copy's body bumps into things the real car never touched and got crushed while that one looked new.
    // It may only dent while the real one is taking damage; whoever drives it here himself dents it as usual.
    struct Dents {
        static constexpr uint32_t kCrashMs = 2000u;
        uint32_t body = 1000u, crashMs = 0;
        bool crashed = false;
        int8_t allowed = -1; // what the game was told last; -1: nothing yet

        // True: tell the game `allowed`.
        bool Step(uint32_t realBody, bool localDriver, uint32_t nowMs) {
            if (realBody != 0 && realBody < body) { crashed = true; crashMs = nowMs; }
            if (realBody != 0) body = realBody;
            if (crashed && nowMs - crashMs >= kCrashMs) crashed = false;
            const int8_t want = localDriver || crashed ? 1 : 0;
            const bool tell = want != allowed;
            allowed = want;
            return tell;
        }
    };

    static constexpr bool CorrectBody(uint32_t actual, uint16_t flags) {
        return actual && actual <= 1000 && DecodeBody(flags) &&
               !(flags & VF_DEAD) && EncodeBody(actual) != (flags & 0xfc00u);
    }

    // A body-only repair can restore doors without changing engine health.
    static bool FullRepair(float previous, float engine, uint16_t oldMask,
                           uint16_t mask, uint16_t flags) {
        if (engine < 990.f || (flags & (VF_ON_FIRE | VF_DEAD))) return false;
        return previous < 850.f || (VehicleDamageMask::DoorBits(oldMask) != 0 &&
               mask == 0 && DecodeBody(flags) == 1000);
    }

    static bool SetEngine(float actual, float target) {
        return std::fabs(actual - target) >= 1.0f ||
               (actual < 400.0f) != (target < 400.0f) ||
               (actual <= 0.0f) != (target <= 0.0f) ||
               (actual < 0.0f) != (target < 0.0f);
    }

    static float ForwardSpeed(float qx, float qy, float qz, float qw, float vx, float vy) {
        float x, y;
        VehicleWheelDrivePolicy::QuatForwardXY(qx, qy, qz, qw, x, y);
        return std::clamp(x * vx + y * vy, -55.0f, 55.0f);
    }
};

} // namespace gciv::policy
