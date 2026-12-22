#pragma once

// Modular Partner-side world helpers: mission blip diffing, the smooth fade
// regroup state machine, and clean-world ambient pruning. Extracted from
// world_sync.hpp so each concern stays reviewable. No dependency on
// world_sync.hpp: everything the helpers need is injected via small callbacks.

#include "../shared/protocol.hpp"
#include "../shared/mission_blip_policy.hpp"
#include "../shared/mission_warp_policy.hpp"
#include "../shared/ped_combat_policy.hpp"
#include "../shared/ped_room_policy.hpp"
#include "../shared/sync_policies.hpp"
#include "../shared/vehicle_cleanup_policy.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "script_route.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace gciv {

namespace Math {

inline float Clamp(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline float DistSq3D(float ax, float ay, float az, float bx, float by, float bz) {
    float dx = ax - bx, dy = ay - by, dz = az - bz;
    return dx * dx + dy * dy + dz * dz;
}

inline float Dist3D(float ax, float ay, float az, float bx, float by, float bz) {
    return std::sqrt(DistSq3D(ax, ay, az, bx, by, bz));
}

inline float Lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

inline float LerpAngleDeg(float a, float b, float t) {
    float diff = std::fmod(b - a + 540.0f, 360.0f) - 180.0f;
    return std::fmod(a + diff * t + 360.0f, 360.0f);
}

inline void QuatNormalize(float& x, float& y, float& z, float& w) {
    if (!policy::WireSanitizer::SanitizeQuat(x, y, z, w)) {
        x = 0.0f; y = 0.0f; z = 0.0f; w = 1.0f;
    }
}

inline void QuatSlerp(float ax, float ay, float az, float aw,
                      float bx, float by, float bz, float bw,
                      float t,
                      float& ox, float& oy, float& oz, float& ow) {
    if (!policy::WireSanitizer::SanitizeQuat(ax, ay, az, aw) ||
        !policy::WireSanitizer::SanitizeQuat(bx, by, bz, bw)) {
        ox = 0.0f; oy = 0.0f; oz = 0.0f; ow = 1.0f;
        return;
    }
    if (!policy::WireSanitizer::IsFinite(t)) t = 0.0f;
    float dot = ax * bx + ay * by + az * bz + aw * bw;
    if (dot < 0.0f) {
        bx = -bx; by = -by; bz = -bz; bw = -bw;
        dot = -dot;
    }
    if (dot > 0.9995f) {
        ox = Lerp(ax, bx, t);
        oy = Lerp(ay, by, t);
        oz = Lerp(az, bz, t);
        ow = Lerp(aw, bw, t);
        QuatNormalize(ox, oy, oz, ow);
        return;
    }
    dot = Clamp(dot, -1.0f, 1.0f);
    float theta0 = std::acos(dot);
    float theta  = theta0 * t;
    float sinT   = std::sin(theta);
    float sinT0  = std::sin(theta0);
    float s0 = std::cos(theta) - dot * sinT / sinT0;
    float s1 = sinT / sinT0;
    ox = s0 * ax + s1 * bx;
    oy = s0 * ay + s1 * by;
    oz = s0 * az + s1 * bz;
    ow = s0 * aw + s1 * bw;
    QuatNormalize(ox, oy, oz, ow);
}

} // namespace Math

// Clean Getaway uses the existing wash icon as its objective until the lockup blip returns.
inline bool FindCleanGetawayWashBlip(bool inMission, bool hasObjective, Vec3Native& pos, int32_t& color) {
    using Policy = policy::MissionBlipPolicy;
    if (!inMission || hasObjective) return false;

    const auto sprite = Policy::kCarWashSprite;
    for (iv::Blip blip = iv::GetFirstBlipInfoId(sprite), seen = 0;
         iv::DoesBlipExist(blip) && seen < 8;
         blip = iv::GetNextBlipInfoId(sprite), ++seen) {
        if (iv::GetBlipInfoIdDisplay(blip) == 0) continue;
        iv::GetBlipColour(blip, &color);
        if (!Policy::CanUseCarWash(inMission, hasObjective, color)) continue;
        iv::GetBlipCoords(blip, &pos);
        if ((std::fabs(pos.x) <= 0.1f && std::fabs(pos.y) <= 0.1f) ||
            !policy::WireSanitizer::IsValidWorldPos(pos.x, pos.y, pos.z)) continue;
        return true;
    }
    return false;
}

// While the Host is wanted the game itself puts blips on the police chasing him. They look like
// enemy blips, and the Partner (and the objective warp) took them for the mission objective. A
// mission script only marks peds it created or claimed, never ones that are still ambient.
inline bool IsPoliceChaseBlip(iv::Blip blip) {
    constexpr uint32_t kPedBlip = 2;
    uint32_t wanted = 0;
    iv::StoreWantedLevel(iv::GetPlayerId(), &wanted);
    if (wanted == 0) return false;
    if (iv::GetBlipInfoIdType(blip) != kPedBlip) return false;
    const iv::Ped ped = iv::GetBlipInfoIdPedIndex(blip);
    return iv::DoesCharExist(ped) && IVHooks::Instance().IsPedAmbient(ped);
}

// Host: the peds a mission blip is attached to, red for an enemy, anything else for a friend.
inline void CollectMarkedPeds(std::unordered_map<iv::Ped, policy::PedCombatPolicy::Mark>& out) {
    using Mark = policy::PedCombatPolicy::Mark;
    constexpr uint32_t kPedBlip = 2;
    constexpr uint8_t kRed = 1;
    out.clear();
    for (uint32_t sprite : policy::MissionBlipPolicy::kSprites) {
        int guard = 0;
        for (iv::Blip b = iv::GetFirstBlipInfoId(sprite); iv::DoesBlipExist(b) && guard++ < 64;
             b = iv::GetNextBlipInfoId(sprite)) {
            if (iv::GetBlipInfoIdType(b) != kPedBlip) continue;
            int32_t colour = 0;
            iv::GetBlipColour(b, &colour);
            out[iv::GetBlipInfoIdPedIndex(b)] =
                policy::BlipColourPolicy::HudColourToBlipColour(colour) == kRed ? Mark::Red : Mark::Other;
        }
    }
}

template <typename RemoteMap>
inline void CaptureWorldBlips(const RemoteMap& remotes, WorldStatePayload& ws) {
    // Collect active mission/objective blips (exclude our own remote player blips)
    std::unordered_set<iv::Blip> ownBlips;
    for (const auto& kv : remotes) {
        if (kv.second.blip != 0) ownBlips.insert(kv.second.blip);
        if (kv.second.coordBlip != 0) ownBlips.insert(kv.second.coordBlip);
    }

    uint8_t count = 0;
    using Policy = policy::MissionBlipPolicy;
    auto add = [&](iv::Blip b, bool routed) {
        if (count == MAX_SYNCED_BLIPS || ownBlips.count(b) || iv::GetBlipInfoIdDisplay(b) == 0 || IsPoliceChaseBlip(b)) return;
        Vec3Native pos{};
        int32_t col = 0;
        iv::GetBlipCoords(b, &pos);
        iv::GetBlipColour(b, &col);
        if (std::fabs(pos.x) <= 0.1f && std::fabs(pos.y) <= 0.1f) return;
        const auto sprite = static_cast<uint8_t>(iv::GetBlipSprite(b));
        for (uint8_t k = 0; k < count; ++k) {
            if (Policy::Duplicate(sprite, ws.blips[k].sprite, Math::Dist3D(ws.blips[k].x, ws.blips[k].y, ws.blips[k].z,
                                  pos.x, pos.y, pos.z))) return;
        }
        auto& dst = ws.blips[count++];
        dst.x         = pos.x;
        dst.y         = pos.y;
        dst.z         = pos.z;
        dst.color     = policy::BlipColourPolicy::HudColourToBlipColour(col);
        dst.sprite    = sprite;
        dst.isMission = routed || Policy::IsMissionObjective(sprite, ws.inMission != 0) ? 1 : 0;
    };
    // First, because the Partner draws his own route to the first objective.
    if (const iv::Blip b = ScriptRoute::Instance().Marker()) add(b, true);
    for (uint32_t sp : Policy::kSprites) {
        int guard = 0;
        for (iv::Blip b = iv::GetFirstBlipInfoId(sp); iv::DoesBlipExist(b) && guard++ < 64; b = iv::GetNextBlipInfoId(sp)) add(b, false);
    }
    // Contact icons do not displace the scripted car-wash objective.
    bool hasObjective = false;
    for (uint8_t i = 0; i < count; ++i) hasObjective |= ws.blips[i].isMission != 0;
    Vec3Native washPos{};
    int32_t washColor = 0;
    if (count < MAX_SYNCED_BLIPS && FindCleanGetawayWashBlip(ws.inMission != 0, hasObjective, washPos, washColor)) {
        ws.blips[count++] = {washPos.x, washPos.y, washPos.z,
                            policy::BlipColourPolicy::HudColourToBlipColour(washColor),
                            policy::MissionBlipPolicy::kCarWashSprite, 1, 0};
    }
    ws.blipCount = count;
}

// ---------------------------------------------------------------------------
// MissionBlipSync: applies Host mission/objective blips on the Partner while
// diffing against the previous set so the active GPS route never flickers.
// ---------------------------------------------------------------------------
class MissionBlipSync {
public:
    void Sync(const WorldStatePayload& ws) {
        uint8_t cnt = std::min<uint8_t>(ws.blipCount, MAX_SYNCED_BLIPS);
        bool unchanged = (cnt == lastCount_ && blips_.size() == cnt);
        if (unchanged) {
            for (uint8_t i = 0; i < cnt; ++i) {
                const auto& a = ws.blips[i];
                const auto& b = lastBlips_[i];
                if (!iv::DoesBlipExist(blips_[i]) || a.color != b.color || a.sprite != b.sprite || a.isMission != b.isMission ||
                    Math::Dist3D(a.x, a.y, a.z, b.x, b.y, b.z) > 2.5f) {
                    unchanged = false;
                    break;
                }
            }
        }
        if (unchanged) return;

        Cleanup();
        lastCount_ = cnt;
        bool routeAssigned = false;
        for (uint8_t i = 0; i < cnt; ++i) {
            const auto& bd = ws.blips[i];
            lastBlips_[i] = bd;
            iv::Blip b = 0;
            iv::AddBlipForCoord(bd.x, bd.y, bd.z, &b);
            if (iv::DoesBlipExist(b)) {
                if (bd.sprite != 0) iv::ChangeBlipSprite(b, bd.sprite);
                iv::SetBlipAsShortRange(b, false);
                if (!routeAssigned && (bd.isMission != 0 || bd.sprite == 8)) {
                    iv::SetRoute(b, true);
                    routeAssigned = true;
                }
                iv::ChangeBlipColour(b, bd.color);
                blips_.push_back(b);
            }
        }
    }

    void Cleanup() {
        for (iv::Blip b : blips_) {
            if (iv::DoesBlipExist(b)) iv::RemoveBlip(b);
        }
        blips_.clear();
        lastCount_ = 0;
    }

    const std::vector<iv::Blip>& Blips() const { return blips_; }

private:
    std::vector<iv::Blip> blips_;
    SyncedBlipData        lastBlips_[MAX_SYNCED_BLIPS]{};
    uint8_t               lastCount_ = 0;
};

// ---------------------------------------------------------------------------
// FadeRegroupController: crash-safe smooth fade regroup. The hard 2.5s timeout
// guarantees the screen is never left faded out even if a vehicle never streams.
// ---------------------------------------------------------------------------
class FadeRegroupController {
public:
    using VehicleLookup = std::function<iv::Vehicle(uint32_t netId)>;
    using SeatPicker    = std::function<int(iv::Vehicle veh, uint32_t netId, int requestedSeat)>;

    struct State {
        bool     active        = false;
        int      stage         = 0;
        uint32_t startMs       = 0;
        uint32_t fadeInStartMs = 0;
        float    x = 0, y = 0, z = 0;
        uint32_t vehNetId      = 0;
        int8_t   seatIndex     = -2;
        bool     warpVehicle   = false; // move the player's own vehicle (with everyone in it)
        float    heading       = 0;
    };

    void Begin(float x, float y, float z, uint32_t vehNetId, int8_t seatIdx, uint32_t nowMs) {
        state_.active    = true;
        rideToCheck_      = 0;
        ownCar_          = false;
        state_.stage     = 0;
        state_.startMs   = nowMs;
        state_.x         = x;
        state_.y         = y;
        state_.z         = z;
        state_.vehNetId  = vehNetId;
        state_.seatIndex = seatIdx;
        state_.warpVehicle = false;
        state_.heading = 0;
        iv::RequestCollisionAtPosn(x, y, z);
        iv::DoScreenFadeOut(250);
    }

    // Same fade, but the player's current vehicle is moved with all its occupants (NPC passengers
    // included) instead of the player alone. Falls back to a plain warp if he is no longer in a car.
    void BeginVehicle(float x, float y, float z, float heading, uint32_t nowMs) {
        Begin(x, y, z, 0, -2, nowMs);
        state_.warpVehicle = true;
        state_.heading = heading;
    }

    // Keep a just-warped car still until the street under it exists, then stand it on the ground.
    void BeginSettle(iv::Vehicle car, float x, float y, float z, uint32_t nowMs) {
        landing_.active = false;
        ReleaseSettle();
        settle_ = {car, x, y, z, nowMs, 0, true};
        iv::FreezeCarPosition(car, true);
    }

    void TickSettle(uint32_t nowMs) {
        using P = policy::MissionWarpPolicy;
        TickLanding(nowMs);
        if (!settle_.active) return;
        if (!iv::DoesVehicleExist(settle_.car)) { settle_.active = false; return; }
        if (nowMs - settle_.nextMs < P::kSettleStepMs) return;
        settle_.nextMs = nowMs;
        iv::RequestCollisionAtPosn(settle_.x, settle_.y, settle_.z);
        const float probeZ = settle_.z + P::kProbeAbove;
        float groundZ = 0.0f;
        const bool found = iv::GetGroundZFor3dCoord(settle_.x, settle_.y, probeZ, &groundZ);
        const auto act = P::SettleStep(found, groundZ, probeZ, nowMs - settle_.startMs);
        if (act == P::SettleAction::Wait) return;
        if (act == P::SettleAction::Place) PlaceOnGround(settle_.car, settle_.x, settle_.y, groundZ);
        GCIV_LOG("FadeRegroup: car %s (ground z %.1f, target z %.1f)",
                 act == P::SettleAction::Place ? "placed on the ground" : "settle gave up", found ? groundZ : 0.0f, settle_.z);
        ReleaseSettle();
        if (act == P::SettleAction::Place) BeginLandingWatch(nowMs, groundZ);
    }

    static void PlaceOnGround(iv::Vehicle car, float x, float y, float groundZ) {
        iv::SetCarCoordinates(car, x, y, groundZ + policy::MissionWarpPolicy::kCarCentreAboveGround);
        iv::SetCarOnGroundProperly(car);
    }

    void BeginLandingWatch(uint32_t nowMs, float groundZ) {
        landing_ = {settle_.car, settle_.x, settle_.y, groundZ, 0.0f, 0.0f, nowMs, 0, true};
        iv::GetCarHeading(landing_.car, &landing_.heading);
        float x = 0, y = 0;
        iv::GetCarCoordinates(landing_.car, &x, &y, &landing_.restZ);
    }

    void TickLanding(uint32_t nowMs) {
        using P = policy::MissionWarpPolicy;
        if (!landing_.active) return;
        if (!iv::DoesVehicleExist(landing_.car)) { landing_.active = false; return; }
        float x = 0, y = 0, z = 0, qx = 0, qy = 0, qz = 0, qw = 1;
        iv::GetCarCoordinates(landing_.car, &x, &y, &z);
        iv::GetVehicleQuaternion(landing_.car, &qx, &qy, &qz, &qw);
        const auto step = P::LandingStep(P::UpZ(qx, qy), z - landing_.restZ, std::hypot(x - landing_.x, y - landing_.y),
                                         nowMs - landing_.sinceMs, landing_.tries);
        if (step == P::Landing::Watch) return;
        if (step == P::Landing::Done) {
            landing_.active = false;
#ifdef GCIV_PLAYTEST
            GCIV_LOG("Landing: up=%.2f rise=%.2f moved=%.1f tries=%d", P::UpZ(qx, qy), z - landing_.restZ,
                     std::hypot(x - landing_.x, y - landing_.y), landing_.tries);
#endif
            return;
        }
        float dx = 0, dy = 0, groundZ = 0;
        P::LandingOffset(++landing_.tries, landing_.heading, &dx, &dy);
        if (!iv::GetGroundZFor3dCoord(landing_.x + dx, landing_.y + dy, landing_.groundZ + P::kProbeAbove, &groundZ) ||
            std::fabs(groundZ - landing_.groundZ) > P::kProbeAbove) return; // no street there: next side on the next tick
        const float half = landing_.heading * 0.00872664626f;
        iv::SetVehicleQuaternion(landing_.car, 0.0f, 0.0f, std::sin(half), std::cos(half));
        PlaceOnGround(landing_.car, landing_.x + dx, landing_.y + dy, groundZ);
        iv::SetCarForwardSpeed(landing_.car, 0.0f);
        iv::GetCarCoordinates(landing_.car, &x, &y, &landing_.restZ);
        landing_.sinceMs = nowMs;
        GCIV_LOG("FadeRegroup: car tipped over on landing, try %d at (%.1f, %.1f)", landing_.tries, x, y);
    }

    void ReleaseSettle() {
        if (settle_.active && iv::DoesVehicleExist(settle_.car)) iv::FreezeCarPosition(settle_.car, false);
        settle_.active = false;
    }

    void Tick(uint32_t nowMs, iv::Ped localPed, const VehicleLookup& lookup,
              const SeatPicker& pickSeat = nullptr) {
        if (!state_.active) return;
        const uint32_t rideNetId = state_.vehNetId;
        Step(nowMs, localPed, lookup, pickSeat);
        if (state_.active || rideNetId == 0 || ownCar_) return;
        rideToCheck_ = rideNetId;
    }

    // The Host's vehicle he was to sit in, once after the fade; 0: none. It may not have streamed in yet (a
    // truck takes seconds) or may still be on its way, so the caller makes sure he really sits in it.
    uint32_t TakeRideToCheck() { return std::exchange(rideToCheck_, 0u); }

    bool Active() const { return state_.active; }
    void SetActive(bool active) { state_.active = active; }
    void Reset() { ReleaseSettle(); state_ = State{}; rideToCheck_ = 0; }

private:
    void Step(uint32_t nowMs, iv::Ped localPed, const VehicleLookup& lookup, const SeatPicker& pickSeat) {

        // Hard 2.5s safety timeout: NEVER leave the player stuck faded out!
        if (nowMs - state_.startMs >= 2500) {
            iv::DoScreenFadeIn(250);
            iv::SetPlayerControl(iv::GetPlayerId(), true);
            state_.active = false;
            return;
        }

        auto chooseSeat = [&](iv::Vehicle v, int req) -> int {
            if (pickSeat) return pickSeat(v, state_.vehNetId, req);
            if (req >= 0 && iv::IsCarPassengerSeatFree(v, static_cast<uint32_t>(req))) return req;
            uint32_t maxP = 0;
            iv::GetMaximumNumberOfPassengers(v, &maxP);
            for (uint32_t s = 0; s < std::min<uint32_t>(maxP, 8); ++s) {
                if (iv::IsCarPassengerSeatFree(v, s)) return static_cast<int>(s);
            }
            return -1;
        };

        if (state_.stage == 0) {
            if (iv::IsScreenFadedOut() || (nowMs - state_.startMs >= 400)) {
                iv::RequestCollisionAtPosn(state_.x, state_.y, state_.z);
                bool seated = false;
                if (state_.warpVehicle && iv::IsCharInAnyCar(localPed)) {
                    iv::Vehicle own = 0;
                    iv::StoreCarCharIsInNoSave(localPed, &own);
                    if (iv::DoesVehicleExist(own)) {
                        iv::SetCarCoordinates(own, state_.x, state_.y, state_.z);
                        iv::SetCarHeading(own, state_.heading);
                        iv::SetCarOnGroundProperly(own);
                        BeginSettle(own, state_.x, state_.y, state_.z, nowMs);
                        seated = true;
                    }
                }
                if (!seated && state_.vehNetId != 0 && state_.seatIndex >= 0) {
                    iv::Vehicle v = lookup(state_.vehNetId);
                    if (iv::DoesVehicleExist(v)) {
                        seated = iv::IsCharInCar(localPed, v);
                        if (!seated) {
                            int useSeat = chooseSeat(v, state_.seatIndex);
                            if (useSeat >= 0) {
                                iv::LockCarDoors(v, 1);
                                iv::WarpCharIntoCarAsPassenger(localPed, v, static_cast<uint32_t>(useSeat));
                                seated = iv::IsCharInCar(localPed, v);
                            }
                        }
                    }
                }
                if (!seated && state_.vehNetId != 0 && iv::IsCharInAnyCar(localPed)) {
                    // No seat in the Host car (full, or not streamed in yet 600 m away): take my own
                    // (Wingman) car along instead of leaving him on foot next to nothing.
                    iv::Vehicle own = 0;
                    iv::Ped drv = 0;
                    iv::StoreCarCharIsInNoSave(localPed, &own);
                    if (iv::DoesVehicleExist(own)) iv::GetDriverOfCar(own, &drv);
                    if (policy::MissionWarpPolicy::KeepOwnCar(true, false, drv == localPed)) {
                        float nx = 0, ny = 0, nz = 0, nh = 0, px = state_.x, py = state_.y;
                        float hd = 0;
                        iv::GetCarHeading(own, &hd);
                        if (iv::GetClosestCarNodeWithHeading(state_.x, state_.y, state_.z, &nx, &ny, &nz, &nh)) {
                            hd = nh;
                            std::vector<iv::Vehicle> cars;
                            std::vector<policy::MissionWarpPolicy::CarSpot> spots;
                            iv::GetAllVehicleHandles(cars);
                            for (iv::Vehicle c : cars) {
                                if (c == own || !iv::DoesVehicleExist(c)) continue;
                                policy::MissionWarpPolicy::CarSpot at{};
                                iv::GetCarCoordinates(c, &at.x, &at.y, &at.z);
                                spots.push_back(at);
                            }
                            policy::MissionWarpPolicy::BesideHost(state_.x, state_.y, state_.z, nh,
                                                                 spots.data(), spots.size(), &px, &py);
                        }
                        iv::SetCarCoordinates(own, px, py, state_.z);
                        iv::SetCarHeading(own, hd);
                        iv::SetCarOnGroundProperly(own);
                        BeginSettle(own, px, py, state_.z, nowMs);
                        seated = ownCar_ = true;
                        GCIV_LOG("FadeRegroup: no seat in Host car, moved own car with the Partner to (%.0f, %.0f)", px, py);
                    }
                }
                if (!seated) {
                    const float feetZ = policy::PedVerticalSyncPolicy::CenterZToFeetZ(state_.z + 0.3f);
                    uint32_t interior = 0;
                    iv::GetInteriorAtCoords(state_.x, state_.y, state_.z, &interior);
                    const float off = policy::MissionWarpPolicy::FootOffset(interior != 0);
                    if (iv::IsCharInAnyCar(localPed)) {
                        iv::WarpCharFromCarToCoord(localPed, state_.x + off, state_.y + off, feetZ);
                    } else {
                        iv::SetCharCoordinates(localPed, state_.x + off, state_.y + off, feetZ);
                    }
                }
                iv::DoScreenFadeIn(350);
                state_.stage = (state_.vehNetId != 0 && !seated) ? 2 : 1;
                state_.fadeInStartMs = nowMs;
            }
        } else if (state_.stage == 2) {
            // Vehicle may still be streaming in after a long warp -> seat into a free unreserved seat
            iv::Vehicle v = lookup(state_.vehNetId);
            if (iv::DoesVehicleExist(v)) {
                int useSeat = chooseSeat(v, -1);
                if (useSeat >= 0) {
                    iv::LockCarDoors(v, 1);
                    iv::WarpCharIntoCarAsPassenger(localPed, v, static_cast<uint32_t>(useSeat));
                }
                iv::SetPlayerControl(iv::GetPlayerId(), true);
                state_.active = false;
            } else if (nowMs - state_.fadeInStartMs >= 1500) {
                iv::SetPlayerControl(iv::GetPlayerId(), true);
                state_.active = false;
            }
        } else if (state_.stage == 1) {
            if (iv::IsScreenFadedIn() || (nowMs - state_.fadeInStartMs >= 600)) {
                iv::SetPlayerControl(iv::GetPlayerId(), true);
                state_.active = false;
            }
        }
    }

    struct Settle {
        iv::Vehicle car = 0;
        float x = 0, y = 0, z = 0;
        uint32_t startMs = 0, nextMs = 0;
        bool active = false;
    };
    State state_{};
    uint32_t rideToCheck_ = 0;
    bool ownCar_ = false; // he kept his own car: the Host's was full
    Settle settle_{};
    struct LandingWatch {
        iv::Vehicle car = 0;
        float x = 0, y = 0, groundZ = 0, restZ = 0, heading = 0;
        uint32_t sinceMs = 0;
        int tries = 0;
        bool active = false;
    };
    LandingWatch landing_{};
};

// ---------------------------------------------------------------------------
// AmbientWorldPruner: clean-world mode helper. Deletes a small budget of pure
// ambient peds/vehicles each pass, never touching synced, mission or occupied
// entities (warping seated peds out to delete them can crash GTA IV).
// ---------------------------------------------------------------------------
// Keeps free ped slots for scripts (see PedRoomPolicy). Both roles, every tick.
class PedRoomKeeper {
public:
    // Cheap: only looks at the pool's own counter.
    bool Wanted(bool jumped) {
        using P = policy::PedRoomPolicy;
        const size_t used = IVHooks::Instance().PedPoolUsed();
        running_ = P::Start(used, running_, jumped);
        return running_ && (!emptyPassMs_ || P::Again(GetTickCount() - emptyPassMs_, used, emptyPassPeds_));
    }

    template <typename Anchors>
    void Tick(const Anchors& players, const std::unordered_set<iv::Ped>& reserved) {
        using P = policy::PedRoomPolicy;
        iv::GetAllPedHandles(peds_);
        const size_t before = peds_.size();
        uint32_t group = 0;
        iv::GetPlayerGroup(iv::GetPlayerId(), &group);
        int removed = 0;
#ifdef GCIV_PLAYTEST
        int kept[6]{};
#endif
        for (iv::Ped p : peds_) {
            if (removed >= P::kPerPass || before - static_cast<size_t>(removed) <= P::kRoomy) break;
            if (!iv::DoesCharExist(p)) continue;
            float x = 0, y = 0, z = 0, nearest = 1e9f;
            iv::GetCharCoordinates(p, &x, &y, &z);
            for (const auto& a : players) nearest = std::min(nearest, Math::Dist3D(x, y, z, a.x, a.y, a.z));
            const bool ambient = IVHooks::Instance().IsPedAmbient(p), seated = iv::IsCharInAnyCar(p), busy = Busy(p, group),
                       seen = iv::IsCharOnScreen(p);
            if (!P::CanGo(ambient, seated, reserved.count(p) != 0, busy, seen, nearest)) {
#ifdef GCIV_PLAYTEST
                ++kept[!ambient ? 0 : seated ? 1 : reserved.count(p) ? 2 : busy ? 3 : nearest < P::kFarM ? 4 : 5];
#endif
                continue;
            }
            iv::DeleteChar(&p);
            ++removed;
        }
#ifdef GCIV_PLAYTEST
        GCIV_LOG("PedTrace: pass %u peds, removed %d, kept: script %d seated %d reserved %d busy %d near %d seen %d",
                 static_cast<unsigned>(before), removed, kept[0], kept[1], kept[2], kept[3], kept[4], kept[5]);
#endif
        emptyPassMs_ = removed ? 0u : (GetTickCount() | 1u);
        emptyPassPeds_ = before;
        if (removed >= 5) GCIV_LOG("PedRoom: %u peds in the world, removed %d far passers-by", static_cast<unsigned>(before), removed);
    }

private:
    static bool Busy(iv::Ped p, uint32_t playerGroup) {
        constexpr uint32_t kCop = 2; // what GET_PED_TYPE says for police (measured)
        uint32_t type = 0;
        iv::GetPedType(p, &type);
        return iv::IsPedInCombat(p) || iv::IsCharGettingInToACar(p) || type == kCop ||
               iv::IsGroupMember(p, playerGroup);
    }

    std::vector<iv::Ped> peds_;
    uint32_t emptyPassMs_ = 0;
    size_t emptyPassPeds_ = 0;
    bool running_ = false;
};

class AmbientWorldPruner {
public:
    struct Hooks {
        // Adds handles that must survive pruning (remote + synced partner peds).
        std::function<void(std::unordered_set<iv::Ped>&)> collectKeepPeds;
        // Adds vehicles that must survive pruning (synced partner vehicles).
        std::function<void(std::unordered_set<iv::Vehicle>&)> collectKeepVehicles;
    };

    void Prune(iv::Ped localPed, const Hooks& hooks,
               std::vector<iv::Ped>& tmpPeds, std::vector<iv::Vehicle>& tmpVehs) {
        using Cleanup = policy::VehicleCleanupPolicy;
        IVHooks::Instance().SetTickPhase("world.PruneSetup");
        std::unordered_set<iv::Vehicle> keepVehs;
        std::unordered_set<iv::Ped>     keepPeds;

        keepPeds.insert(localPed);
        if (hooks.collectKeepPeds) hooks.collectKeepPeds(keepPeds);

        if (iv::IsCharInAnyCar(localPed)) {
            iv::Vehicle v = 0;
            iv::StoreCarCharIsInNoSave(localPed, &v);
            if (v != 0) keepVehs.insert(v);
        }
        iv::Vehicle lastCar = 0;
        iv::GetPlayersLastCarNoSave(&lastCar);
        if (lastCar != 0) keepVehs.insert(lastCar);
        if (hooks.collectKeepVehicles) hooks.collectKeepVehicles(keepVehs);

        // Prune pure ambient population peds on foot + orphaned dead/leaked non-keep peds on Partner
        IVHooks::Instance().SetTickPhase("world.PrunePeds");
        float plx = 0, ply = 0, plz = 0;
        iv::GetCharCoordinates(localPed, &plx, &ply, &plz);
        uint32_t localInterior = 0;
        iv::GetInteriorFromChar(localPed, &localInterior);
        const bool inMission = iv::GetMissionFlag();
        iv::GetAllPedHandles(tmpPeds);
        const int pedBudget = (tmpPeds.size() > 50) ? 16 : 12;
        int removedPeds = 0;
        for (iv::Ped p : tmpPeds) {
            if (removedPeds >= pedBudget) break;
            if (keepPeds.count(p)) continue;
            if (!iv::DoesCharExist(p)) continue;
            const bool ambient = IVHooks::Instance().IsPedAmbient(p);
            const auto action = Cleanup::ClassifyPed(
                iv::IsCharInAnyCar(p), ambient, inMission,
                !ambient && !inMission && iv::IsCharDead(p), tmpPeds.size() > 52);
            if (action == Cleanup::PedAction::Remove) {
                iv::Ped copy = p;
                iv::DeleteChar(&copy);
                ++removedPeds;
                continue;
            }
            // Under pool pressure (>52), reap distant orphaned mission-flagged peds outside local interior
            if (action == Cleanup::PedAction::CheckDistance) {
                float px = 0, py = 0, pz = 0;
                iv::GetCharCoordinates(p, &px, &py, &pz);
                if (Math::Dist3D(plx, ply, plz, px, py, pz) > 50.0f) {
                    uint32_t pedInt = 0;
                    iv::GetInteriorFromChar(p, &pedInt);
                    if (pedInt == 0 || pedInt != localInterior) {
                        iv::Ped copy = p;
                        iv::DeleteChar(&copy);
                        ++removedPeds;
                    }
                }
            }
        }

        // Leave occupied traffic to the engine, even beyond streaming distance.
        IVHooks::Instance().SetTickPhase("world.PruneVehs");
        iv::GetAllVehicleHandles(tmpVehs);
        int removedVehs = 0;
        for (iv::Vehicle v : tmpVehs) {
            if (removedVehs >= 4) break;
            if (keepVehs.count(v)) continue;
            if (!iv::DoesVehicleExist(v)) continue;
            if (iv::IsCarAMissionCar(v)) continue;
            float vx = 0, vy = 0, vz = 0;
            iv::GetCarCoordinates(v, &vx, &vy, &vz);
            float dist = Math::Dist3D(plx, ply, plz, vx, vy, vz);
            if (dist < Cleanup::kMinDistance) continue;
            iv::Ped drv = 0;
            iv::GetDriverOfCar(v, &drv);
            uint32_t numPass = UINT32_MAX; // Missing count must not look empty.
            iv::GetNumberOfPassengers(v, &numPass);
            if (!Cleanup::CanRemoveCar(dist, drv, numPass)) continue;
            iv::Vehicle copy = v;
            iv::DeleteCar(&copy);
            ++removedVehs;
        }
        IVHooks::Instance().SetTickPhase("world.Tick");
    }
};

} // namespace gciv
