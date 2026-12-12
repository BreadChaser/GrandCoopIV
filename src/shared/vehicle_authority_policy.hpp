#pragma once

#include "sync_policies.hpp"

namespace gciv::policy {

struct VehicleAuthority {
    enum class Action { Enter, TakeWheel, Drive, Release, Wait, Playback };
    bool seated = false;
    bool waiting = false;
    uint32_t source = 0;
    uint32_t stamp = 0;

    // Compare only stamps from the same sender. Local receive time drives interpolation.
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

    static bool SetEngine(float actual, float target) {
        return std::fabs(actual - target) >= 35.0f ||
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
