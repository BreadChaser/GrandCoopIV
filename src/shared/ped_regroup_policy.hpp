#pragma once

#include <cstdint>

namespace gciv::policy {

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
