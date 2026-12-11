#pragma once

// Modular Partner-side world helpers: mission blip diffing, the smooth fade
// regroup state machine, and clean-world ambient pruning. Extracted from
// world_sync.hpp so each concern stays reviewable. No dependency on
// world_sync.hpp: everything the helpers need is injected via small callbacks.

#include "../shared/protocol.hpp"
#include "../shared/mission_blip_policy.hpp"
#include "../shared/sync_policies.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_set>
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
                if (a.color != b.color || a.sprite != b.sprite || a.isMission != b.isMission ||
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
    };

    void Begin(float x, float y, float z, uint32_t vehNetId, int8_t seatIdx, uint32_t nowMs) {
        state_.active    = true;
        state_.stage     = 0;
        state_.startMs   = nowMs;
        state_.x         = x;
        state_.y         = y;
        state_.z         = z;
        state_.vehNetId  = vehNetId;
        state_.seatIndex = seatIdx;
        iv::RequestCollisionAtPosn(x, y, z);
        iv::DoScreenFadeOut(250);
    }

    void Tick(uint32_t nowMs, iv::Ped localPed, const VehicleLookup& lookup,
              const SeatPicker& pickSeat = nullptr) {
        if (!state_.active) return;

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
                if (state_.vehNetId != 0 && state_.seatIndex >= 0) {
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
                if (!seated) {
                    const float feetZ = policy::PedVerticalSyncPolicy::CenterZToFeetZ(state_.z + 0.3f);
                    if (iv::IsCharInAnyCar(localPed)) {
                        iv::WarpCharFromCarToCoord(localPed, state_.x + 1.8f, state_.y + 1.8f, feetZ);
                    } else {
                        iv::SetCharCoordinates(localPed, state_.x + 1.8f, state_.y + 1.8f, feetZ);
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

    bool Active() const { return state_.active; }
    void SetActive(bool active) { state_.active = active; }
    void Reset() { state_ = State{}; }

private:
    State state_{};
};

// ---------------------------------------------------------------------------
// AmbientWorldPruner: clean-world mode helper. Deletes a small budget of pure
// ambient peds/vehicles each pass, never touching synced, mission or occupied
// entities (warping seated peds out to delete them can crash GTA IV).
// ---------------------------------------------------------------------------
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
        const bool partnerNoMission = !iv::GetMissionFlag();
        iv::GetAllPedHandles(tmpPeds);
        const int pedBudget = (tmpPeds.size() > 50) ? 16 : 12;
        int removedPeds = 0;
        for (iv::Ped p : tmpPeds) {
            if (removedPeds >= pedBudget) break;
            if (keepPeds.count(p)) continue;
            if (!iv::DoesCharExist(p)) continue;
            bool isAmbient = IVHooks::Instance().IsPedAmbient(p);
            if (isAmbient) {
                if (iv::IsCharInAnyCar(p)) continue;
                iv::Ped copy = p;
                iv::DeleteChar(&copy);
                ++removedPeds;
                continue;
            }
            if (!partnerNoMission) continue;
            // Orphaned dead corpse (e.g. leaked mission ped from earlier hot-reload/fight)
            if (iv::IsCharDead(p)) {
                if (iv::IsCharInAnyCar(p)) {
                    float px = 0, py = 0, pz = 0;
                    iv::GetCharCoordinates(p, &px, &py, &pz);
                    iv::WarpCharFromCarToCoord(p, px, py, pz + 1.0f);
                }
                iv::Ped copy = p;
                iv::DeleteChar(&copy);
                ++removedPeds;
                continue;
            }
            // Under pool pressure (>52), reap distant orphaned mission-flagged peds outside local interior
            if (tmpPeds.size() > 52 && !iv::IsCharInAnyCar(p)) {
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

        // Prune un-synced ambient cars > 28m away (and ambient-only occupied traffic cars > 38m away)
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
            if (dist < 28.0f) continue;
            iv::Ped drv = 0;
            iv::GetDriverOfCar(v, &drv);
            uint32_t numPass = 0;
            iv::GetNumberOfPassengers(v, &numPass);
            if (iv::DoesCharExist(drv) || numPass > 0) {
                if (dist < 38.0f) continue;
                // Break the ambient car/driver deadlock: only reap if ALL occupants are non-keep ambient peds
                bool allAmbient = true;
                std::vector<iv::Ped> occs;
                if (iv::DoesCharExist(drv)) {
                    if (keepPeds.count(drv) || !IVHooks::Instance().IsPedAmbient(drv)) allAmbient = false;
                    else occs.push_back(drv);
                }
                if (allAmbient && numPass > 0) {
                    uint32_t maxSeats = 0;
                    iv::GetMaximumNumberOfPassengers(v, &maxSeats);
                    if (maxSeats > 8) maxSeats = 8;
                    for (uint32_t s = 0; s < maxSeats; ++s) {
                        iv::Ped occ = 0;
                        iv::GetCharInCarPassengerSeat(v, s, &occ);
                        if (!iv::DoesCharExist(occ)) continue;
                        if (keepPeds.count(occ) || !IVHooks::Instance().IsPedAmbient(occ)) {
                            allAmbient = false;
                            break;
                        }
                        occs.push_back(occ);
                    }
                }
                if (!allAmbient) continue;
                for (iv::Ped occ : occs) {
                    iv::WarpCharFromCarToCoord(occ, vx, vy, vz + 1.5f);
                    iv::Ped copyP = occ;
                    iv::DeleteChar(&copyP);
                }
            }
            iv::Vehicle copy = v;
            iv::DeleteCar(&copy);
            ++removedVehs;
        }
        IVHooks::Instance().SetTickPhase("world.Tick");
    }
};

} // namespace gciv
