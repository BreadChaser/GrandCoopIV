#pragma once

#include <cstdint>

namespace gciv::policy {

struct MissionSeatPolicy {
    static constexpr int kDriver = -1;
    static constexpr int kNoSeat = -2;
    static constexpr uint16_t kDriverBit = 1u << 8;
    static constexpr uint32_t kClaimMs = 8000;

    static uint16_t SeatBit(int seat) {
        if (seat == kDriver) return kDriverBit;
        return seat >= 0 && seat < 8 ? static_cast<uint16_t>(1u << seat) : 0u;
    }

    static bool IsClaimed(uint16_t claims, int seat) {
        return (claims & SeatBit(seat)) != 0;
    }

    static int AlternatePassenger(uint32_t passengerCount, uint16_t blocked) {
        // Keep the next most useful seat (front passenger) free if a rear exists.
        if (passengerCount > 2 && !IsClaimed(blocked, 2)) return 2;
        for (uint32_t seat = 1; seat < passengerCount && seat < 8; ++seat) {
            if (!IsClaimed(blocked, static_cast<int>(seat))) return static_cast<int>(seat);
        }
        if (passengerCount > 0 && !IsClaimed(blocked, 0)) return 0;
        return kNoSeat;
    }

    static bool IsActive(uint32_t requestedAt, uint32_t nowMs) {
        return requestedAt != 0 && nowMs - requestedAt < kClaimMs;
    }

    static bool CanReserveForGroupMember(bool scriptOwned, bool riding,
                                         float distanceToCar, float carSpeed) {
        return scriptOwned && !riding && distanceToCar <= 3.8f && carSpeed <= 1.0f;
    }

    // A manual claim immediately moves the other player out of the driver
    // seat. Use the same stopped threshold as a cooperative seat swap.
    static bool CanRequestWheel(float speedMps) {
        return speedMps >= 0.f && speedMps <= 1.f;
    }

    static bool HostOwnsDriver(bool hostIsDriver, bool missionNpcIsDriver, uint16_t claims) {
        return hostIsDriver || missionNpcIsDriver || IsClaimed(claims, kDriver);
    }
};

} // namespace gciv::policy
