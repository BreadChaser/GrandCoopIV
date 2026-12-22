#pragma once
// Rig builds only: Ctrl+F6 on foot tails the walking person the mission marks (see PlaytestFollow);
// at the wheel it chases the marked person, whatever he drives.
#ifdef GCIV_PLAYTEST

#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "../shared/mission_warp_policy.hpp"
#include "../shared/playtest_follow_policy.hpp"
#include "../shared/protocol.hpp"
#include "playtest_hotkeys.hpp"
#include "world_env_helpers.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

namespace gciv {

class PlaytestFollowKey {
public:
    // True when it handled the key: stopped a tail, or started one.
    template <class Toast>
    bool Toggle(const WorldStatePayload& ws, const std::vector<iv::Ped>& players, const Toast& toast) {
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (target_) { Stop(me); toast("Playtest: stopped following."); return true; }
        if (!iv::DoesCharExist(me)) return false;
        driving_ = iv::IsCharInAnyCar(me);
        if (!driving_) {
            // On foot while the marked man rides off: onto the nearest free vehicle, then after him.
            driving_ = true;
            const bool rider = Pick(me, ws, players);
            const iv::Vehicle ride = rider ? PlaytestHotkeys::NearestCar(me) : 0;
            if (ride) {
                iv::WarpCharIntoCar(me, ride);
                toast("Playtest: on the nearest vehicle, chasing the marked person.");
                return true;
            }
            target_ = 0;
            driving_ = false;
        }
        if (!Pick(me, ws, players)) return false;
        toast(driving_ ? "Playtest: chasing the marked person." : "Playtest: following the marked person.");
        return true;
    }

    template <class Toast>
    void Tick(uint32_t nowMs, const Toast& toast) {
        if (!target_ || nowMs - lastMs_ < 250u) return;
        lastMs_ = nowMs;
        const iv::Ped me = iv::GetLocalPlayerPed();
        const bool gone = !iv::DoesCharExist(target_) || iv::IsCharDead(target_);
        if (gone || !iv::DoesCharExist(me) || iv::IsCharInAnyCar(me) != driving_ || !iv::IsPlayerControlOn(iv::GetPlayerId())) {
            Stop(me);
            toast(gone ? "Playtest: the person followed is gone." : "Playtest: stopped following.");
            return;
        }
        using F = policy::PlaytestFollow;
        if (driving_) {
            KeepUp(me);
            if (nowMs - orderMs_ < 1000u) return;
            orderMs_ = nowMs;
            const Point to = PosOf(target_);
            iv::Vehicle car = 0;
            iv::StoreCarCharIsInNoSave(me, &car);
            iv::TaskCarDriveToCoord(me, car, to.x, to.y, to.z, 30.0f, 2u, 5.0f);
            moving_ = true;
            if (nowMs - loggedMs_ >= 5000u) {
                loggedMs_ = nowMs;
                GCIV_LOG("Playtest: chase, %.0f m behind", F::Dist(PosOf(me), to));
            }
            return;
        }
        Point go{};
        if (tail_.CatchUp(PosOf(me), go)) {
            iv::SetCharCoordinates(me, go.x, go.y, go.z - 1.0f);
            GCIV_LOG("Playtest: tail lost, moved up to (%.1f, %.1f, %.1f)", go.x, go.y, go.z);
        }
        const auto move = tail_.Update(PosOf(me), PosOf(target_), go);
        if (move == F::Move::Stand) {
            if (moving_) iv::ClearCharTasks(me);
            moving_ = false;
            return;
        }
        moving_ = true;
        iv::TaskGoStraightToCoord(me, go.x, go.y, go.z, move == F::Move::Run ? 3u : 2u, 2000u);
        if (nowMs - loggedMs_ >= 5000u) {
            loggedMs_ = nowMs;
            GCIV_LOG("Playtest: tail %.0f m behind (%.0f m direct)", tail_.Behind(PosOf(me)), F::Dist(PosOf(me), PosOf(target_)));
        }
    }

private:
    using Point = policy::PlaytestFollow::Point;

    // The AI rides too carefully to stay with a fleeing biker: put back on his path when far behind.
    void KeepUp(iv::Ped me) {
        const Point to = PosOf(target_);
        if (tail_.path.empty() || policy::PlaytestFollow::Dist(tail_.path.back(), to) >= 5.0f) tail_.path.push_back(to);
        while (tail_.path.size() > 6) tail_.path.pop_front();
        if (tail_.path.size() < 6 || policy::PlaytestFollow::Dist(PosOf(me), to) < 70.0f) return;
        const Point p = tail_.path.front(), next = tail_.path[1];
        iv::Vehicle car = 0;
        iv::StoreCarCharIsInNoSave(me, &car);
        iv::SetCarCoordinates(car, p.x, p.y, p.z);
        iv::SetCarHeading(car, std::atan2(-(next.x - p.x), next.y - p.y) * 57.29578f);
        iv::SetCarForwardSpeed(car, 18.0f);
        orderMs_ = 0;
        GCIV_LOG("Playtest: chase, moved up to (%.0f, %.0f)", p.x, p.y);
    }


    // The nearest living person marked red who is on foot (or, driving_, in a vehicle).
    bool Pick(iv::Ped me, const WorldStatePayload& ws, const std::vector<iv::Ped>& players) {
        const Point at = PosOf(me);
        std::unordered_map<iv::Ped, policy::PedCombatPolicy::Mark> marks; // a driver outruns the synced blips
        CollectMarkedPeds(marks);
        std::vector<iv::Ped> all;
        iv::GetAllPedHandles(all);
        float best = 400.0f; // farther than a walk: CatchUp brings him there
        for (iv::Ped p : all) {
            if (p == me || !iv::DoesCharExist(p) || iv::IsCharDead(p) || iv::IsCharInAnyCar(p) != driving_ ||
                std::find(players.begin(), players.end(), p) != players.end()) continue;
            const Point c = PosOf(p);
            const float d = policy::PlaytestFollow::Dist(at, c);
            const auto own = marks.find(p);
            const bool marked = own != marks.end() ? own->second == policy::PedCombatPolicy::Mark::Red : Marked(c, ws);
            if (d < best && marked) { best = d; target_ = p; }
        }
        if (!target_) return false;
        tail_ = {};
        GCIV_LOG("Playtest: following ped %d, %.0f m away", target_, best);
        return true;
    }

    static Point PosOf(iv::Ped p) {
        Point c{};
        iv::GetCharCoordinates(p, &c.x, &c.y, &c.z);
        return c;
    }

    static bool Marked(const Point& c, const WorldStatePayload& ws) {
        for (uint8_t b = 0; b < std::min<uint8_t>(ws.blipCount, MAX_SYNCED_BLIPS); ++b) {
            const auto& blip = ws.blips[b];
            if (blip.isMission && policy::MissionWarpPolicy::IsMarked(c.x, c.y, c.z, blip.x, blip.y, blip.z)) return true;
        }
        return false;
    }

    void Stop(iv::Ped me) {
        if (moving_ && iv::DoesCharExist(me)) iv::ClearCharTasks(me);
        target_ = 0;
        moving_ = false;
    }

    iv::Ped target_ = 0;
    policy::PlaytestFollow tail_;
    bool moving_ = false, driving_ = false;
    uint32_t lastMs_ = 0, loggedMs_ = 0, orderMs_ = 0;
};

} // namespace gciv

#endif // GCIV_PLAYTEST
