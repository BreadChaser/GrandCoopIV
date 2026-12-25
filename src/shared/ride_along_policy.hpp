#pragma once

#include <cstdint>

namespace gciv::policy {

// F8 ride-along rules, kept free of game headers so they can be tested on Linux.
struct RideAlongPolicy {
    static constexpr float    kSeatedMaxDistM  = 8.0f;   // inside the car shell, incl. bus and truck rear seats
    static constexpr uint32_t kPendingWindowMs = 6000u;  // wait this long for the Host car replica
    static constexpr uint32_t kRetryEveryMs    = 250u;

    // What the game reports about the local ped relative to the Host's car.
    struct Seating {
        bool  inCar          = false;  // IS_CHAR_IN_CAR (also true while entering or exiting)
        bool  sitting        = false;  // IS_CHAR_SITTING_IN_CAR
        bool  holdsSeat      = false;  // the car's driver or passenger seat lists this ped
        float distToCarM     = 1e9f;   // ped to car centre
    };

    // "Already riding" only when every signal agrees. IS_CHAR_IN_CAR alone is true for a ped
    // that is standing beside the car (stale vehicle pointer), so it must not decide.
    static bool IsTrulySeated(const Seating& s) {
        return s.inCar && s.sitting && s.holdsSeat && s.distToCarM <= kSeatedMaxDistM;
    }

    // The ped has some link to the car or another car but is not properly seated: it has to
    // be moved out before it is warped in again.
    static bool NeedsEjectBeforeSeating(const Seating& s, bool inAnyCar) {
        return !IsTrulySeated(s) && (inAnyCar || s.inCar || s.holdsSeat);
    }

    enum class Press {
        AlreadyRiding,   // truly seated: say so
        SeatNow,         // car replica exists: (re)seat the ped
        WaitForCar,      // Host is driving a car the Partner has no replica of yet
        RequestWingman,  // Host on foot (or car unusable): ask for a Wingman car
    };

    static Press OnF8(bool hostInVehicle, uint32_t hostVehNetId, bool replicaExists,
                      const Seating& seating) {
        if (!hostInVehicle || hostVehNetId == 0u) return Press::RequestWingman;
        if (!replicaExists) return Press::WaitForCar;
        return IsTrulySeated(seating) ? Press::AlreadyRiding : Press::SeatNow;
    }

    enum class Wait { Keep, TrySeat, GiveUp, Cancel };

    // Per-tick decision while a ride is pending on the replica of the Host's car.
    static Wait OnTick(bool hostStillInSameCar, bool replicaExists, uint32_t startMs,
                       uint32_t nowMs) {
        if (!hostStillInSameCar) return Wait::Cancel;
        if (nowMs - startMs >= kPendingWindowMs) return Wait::GiveUp;
        return replicaExists ? Wait::TrySeat : Wait::Keep;
    }

    // After a regroup into the Host's vehicle nobody pressed a key: look a few seconds longer, because the
    // game may still count him as inside while the vehicle, moved or created anew, stands beside him.
    static constexpr uint32_t kWatchMs = 4000u;
    static Wait OnTickAfterRegroup(bool hostStillInSameCar, bool replicaExists, bool seated, bool wasReseated,
                                   uint32_t startMs, uint32_t nowMs) {
        if (seated && (wasReseated || nowMs - startMs >= kWatchMs)) return Wait::Cancel;
        const Wait next = OnTick(hostStillInSameCar, replicaExists, startMs, nowMs);
        return next == Wait::TrySeat && seated ? Wait::Keep : next;
    }

    // The connection broke off while he rode with the Host, and is back: into the car again, wherever it is now.
    enum class Back { Wait, Seat, Regroup, Drop };
    static constexpr uint32_t kBackWindowMs = 15000u;
    static Back OnBack(bool hostKnown, bool hostInVehicle, float distToHost, uint32_t sinceConnectedMs) {
        if (sinceConnectedMs >= kBackWindowMs) return Back::Drop;
        if (!hostKnown || !hostInVehicle) return Back::Wait;
        return distToHost > 65.0f ? Back::Regroup : Back::Seat;
    }

    static bool RetryDue(uint32_t lastTryMs, uint32_t nowMs) {
        return lastTryMs == 0u || nowMs - lastTryMs >= kRetryEveryMs;
    }
};

// Host: a mission moved him across town on foot and puts him into a vehicle only with its opening shot (a boat at
// a jetty: the Partner is left swimming beside it). Once the shot is over the Partner is brought in as well.
// A vehicle he gets into himself is not our business: that takes longer than kFreeMs.
class SceneRide {
public:
    static constexpr uint32_t kWindowMs = 40000u;
    static constexpr uint32_t kFreeMs = 1200u;  // still the mission's doing, this long after it let go of him

    void Moved(uint32_t nowMs, bool inVehicle) {
        armed_ = !inVehicle;
        shot_ = false;
        movedMs_ = nowMs;
    }

    // `directed`: the mission has the camera or his controls. True once: the Partner should get in now.
    bool Tick(uint32_t nowMs, bool inVehicle, bool directed) {
        if (!armed_) return false;
        if (nowMs - movedMs_ >= kWindowMs) return armed_ = false;
        if (directed) {
            shot_ = true;
            freeSinceMs_ = 0;
            return false;
        }
        if (!shot_) {  // the shot begins a moment after the jump, or there is none
            if (nowMs - movedMs_ >= 2 * kFreeMs) armed_ = false;
            return false;
        }
        if (freeSinceMs_ == 0) freeSinceMs_ = nowMs ? nowMs : 1u;
        if (!inVehicle && nowMs - freeSinceMs_ < kFreeMs) return false;
        armed_ = false;
        return inVehicle;
    }

private:
    bool armed_ = false, shot_ = false;
    uint32_t movedMs_ = 0, freeSinceMs_ = 0;
};

} // namespace gciv::policy
