#pragma once

#include "car_entry_policy.hpp"
#include "protocol.hpp"

#include <cstdint>

namespace gciv::policy {

// Compares what a remote player reports doing with what their copy on this screen is doing, and
// reports a mismatch that outlasts network delay. Live, the main complaint was copies frozen in
// place, A-posing or teleporting while the real player moved; these events measure exactly that.
struct AnimAuditPolicy {
    enum Channel : uint8_t { Move, InCar, Crouch, Air, Cover, Ragdoll, Dead, Wheels, kChannels };
    static constexpr uint32_t kGraceMs = 800;       // latency + interpolation allowance
    static constexpr uint32_t kStuckReportMs = 3000;  // an ongoing mismatch is reported here, and again with its length when it ends
    static constexpr float kMoveWant = 1.5f;        // m/s the real player moves at
    static constexpr float kMoveGot = 0.4f;         // m/s below which the copy counts as standing
    static constexpr float kWheelsSpeed = 3.0f;     // m/s a driven car must exceed for the wheels check

    static const char* Name(Channel c) {
        static const char* const kNames[kChannels] = {"move", "car", "crouch", "air", "cover", "ragdoll", "dead", "wheels"};
        return c < kChannels ? kNames[c] : "?";
    }

    // Brief states (a jump, a stumble) are only checked one way: the copy must not keep doing them
    // after the real player stopped, and must not miss a long one.
    static uint8_t Wanted(uint32_t flags, float speed) {
        uint8_t w = 0;
        if (!(flags & (PF_IN_VEHICLE | PF_DEAD | PF_RAGDOLL | PF_IN_CUTSCENE)) && speed >= kMoveWant) w |= 1u << Move;
        if (flags & PF_IN_VEHICLE) w |= 1u << InCar;
        if (flags & PF_DUCKING) w |= 1u << Crouch;
        if (flags & PF_JUMPING) w |= 1u << Air;
        if (flags & PF_IN_COVER) w |= 1u << Cover;
        if (flags & PF_RAGDOLL) w |= 1u << Ragdoll;
        if (flags & PF_DEAD) w |= 1u << Dead;
        // A driven car moving at speed should have its wheels on the road here too (live: the
        // copy of the Host's car floated above the road on the Partner's screen).
        if ((flags & (PF_IN_VEHICLE | PF_DEAD)) == PF_IN_VEHICLE && speed >= kWheelsSpeed) w |= 1u << Wheels;
        return w;
    }

    struct Observed { bool inCar, crouch, air, cover, ragdoll, dead; float speed; bool carOnWheels = true; };

    static uint8_t Got(const Observed& o) {
        uint8_t g = 0;
        if (o.speed > kMoveGot) g |= 1u << Move;
        if (o.inCar) g |= 1u << InCar;
        if (o.crouch) g |= 1u << Crouch;
        if (o.air) g |= 1u << Air;
        if (o.cover) g |= 1u << Cover;
        if (o.ragdoll) g |= 1u << Ragdoll;
        if (o.dead) g |= 1u << Dead;
        if (o.inCar && o.carOnWheels) g |= 1u << Wheels;
        return g;
    }

    // While the player is getting in or out, either car state on the copy is fine. A copy is never
    // killed: lying in ragdoll is how it plays its player's death.
    static uint8_t Settle(uint32_t flags, uint8_t wanted, uint8_t got) {
        if ((flags & PF_DEAD) && (got & (1u << Ragdoll))) {
            got |= 1u << Dead;
            if (!(wanted & (1u << Ragdoll))) got = static_cast<uint8_t>(got & ~(1u << Ragdoll));
        }
        if (!(flags & (PF_ENTERING_CAR | PF_EXITING_CAR))) return got;
        const uint8_t bit = 1u << InCar;
        return static_cast<uint8_t>((got & ~bit) | (wanted & bit));
    }

    // Channels where only "wanted but missing" is a fault (the copy may move, fall or crouch on
    // its own a little longer while catching up).
    static constexpr uint8_t kWantOnly = (1u << Move) | (1u << Air) | (1u << Wheels);

    struct Event { Channel channel; bool wanted; uint32_t ms; bool ongoing; };

    struct State {
        uint32_t since[kChannels] = {};
        bool reported[kChannels] = {};
        bool want[kChannels] = {};
    };

    // Returns the number of events written to out (at most kChannels).
    static int Update(State& s, uint8_t wanted, uint8_t got, uint32_t nowMs, Event* out) {
        int n = 0;
        const uint32_t now = nowMs ? nowMs : 1u;
        for (uint8_t c = 0; c < kChannels; ++c) {
            const uint8_t bit = 1u << c;
            const bool w = (wanted & bit) != 0;
            bool bad = w != ((got & bit) != 0);
            if ((kWantOnly & bit) && !w) bad = false;
            if (bad) {
                if (!s.since[c]) { s.since[c] = now; s.want[c] = w; }
                const uint32_t age = now - s.since[c];
                if (!s.reported[c] && age >= kStuckReportMs) {
                    s.reported[c] = true;
                    out[n++] = {static_cast<Channel>(c), w, age, true};
                }
            } else if (s.since[c]) {
                const uint32_t age = now - s.since[c];
                if (age >= kGraceMs) out[n++] = {static_cast<Channel>(c), s.want[c], age, false};
                s.since[c] = 0;
                s.reported[c] = false;
            }
        }
        return n;
    }
};

} // namespace gciv::policy
