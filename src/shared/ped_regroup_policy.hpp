#pragma once

#include <cstdint>

namespace gciv::policy {

// A model swap can leave the new local character outside its original room.
// Consume the snapshot once, before normal gameplay can cross another portal.
struct ModelSwapRoom {
    uint32_t interior = 0, key = 0;
    float x = 0, y = 0, z = 0;

    uint32_t TakeRepair(bool safe, uint32_t currentInterior, uint32_t currentKey,
                        uint32_t lookup, float px, float py, float pz) {
        const uint32_t saved = key;
        key = 0;
        const float dx = px - x, dy = py - y, dz = pz - z;
        return safe && interior && lookup == interior && !currentInterior && !currentKey &&
               dx * dx + dy * dy + dz * dz <= 0.5f * 0.5f ? saved : 0u;
    }
};

// Sample on actual walk requests (normally 1.3 seconds apart). A straight
// path can keep running into a wall after a script moves an actor indoors.
struct IndoorWalkRetry {
    struct Point {
        float x, y, z;
        float DistanceSquared(Point b) const {
            const float dx = x - b.x, dy = y - b.y, dz = z - b.z;
            return dx * dx + dy * dy + dz * dz;
        }
    };
    Point origin{}, goal{};
    uint32_t start = 0, last = 0;
    unsigned samples = 0;

    bool Stalled(uint32_t now, uint32_t age, Point here, Point target) {
        const float gap = here.DistanceSquared(target);
        if (age > 400 || !(gap >= 16.f && gap <= 9.5f * 9.5f) ||
            here.z - target.z > 1.f || target.z - here.z > 1.f) {
            samples = 0;
            return false;
        }
        if (!samples || now - last > 1800 || origin.DistanceSquared(here) > 0.25f ||
            goal.DistanceSquared(target) > 0.0625f) {
            origin = here;
            goal = target;
            start = now;
            samples = 0;
        }
        last = now;
        if (++samples < 3 || now - start < 2500) return false;
        samples = 0;
        return true;
    }
};

struct PedRegroupPolicy {
    // A request owns a slot only while the candidate still reaches the model
    // loader. Seat, range and pool gates can otherwise bypass its timeout forever.
    static bool ReleaseStream(uint32_t model, bool waitingForLoad) {
        return model != 0 && !waitingForLoad;
    }

    static bool NearMissionPed(bool mission, bool seated, float distance, float dz) {
        return mission && !seated && distance <= 8.0f && dz >= -2.0f && dz <= 2.0f;
    }

    enum class RoomAction { Keep, Bind, Clear };

    static RoomAction Room(uint32_t assigned, uint32_t current, uint32_t localKey,
                           uint32_t localInterior, uint32_t targetInterior) {
        // Respect any room the engine has selected independently.
        if (current && current != assigned) return RoomAction::Keep;
        if (!localInterior || targetInterior != localInterior || !localKey)
            return assigned && current == assigned ? RoomAction::Clear : RoomAction::Keep;
        if (!current) return RoomAction::Bind;
        // Let the engine pick a room again after the player crosses a portal.
        return current == localKey ? RoomAction::Keep : RoomAction::Clear;
    }
};

} // namespace gciv::policy
