#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "../shared/vehicle_dents_policy.hpp"

#include <cmath>
#include <unordered_map>
#include <vector>

namespace gciv {

// The Host measures the dents and fuel tanks of his vehicles, the Partner makes the same ones (VehicleDents).
class VehicleDentsSync {
public:
    using V = policy::VehicleDents;

    // What the Partner has done to one copy.
    struct Looks {
        V::Levels levels{};
        int tank = V::kTankFull;
        bool operator==(const Looks& o) const { return levels == o.levels && tank == o.tank; }
    };

    struct Applied {
        iv::Vehicle car = 0;
        V::Levels target{};
        uint32_t lastMs = 0;
        uint8_t tries = 0;
    };

    // Host: his own car three times a second, the others in turn; what was sent is repeated slowly for a
    // Partner who joined or reloaded meanwhile.
    void TickHost(uint32_t nowMs, const std::unordered_map<uint32_t, iv::Vehicle>& cars, NetClient& net) {
        if (nowMs - lastMs_ < 100u) return;
        lastMs_ = nowMs;
        ++round_;
        iv::Vehicle own = 0;
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (iv::DoesCharExist(me) && iv::IsCharInAnyCar(me)) iv::StoreCarCharIsInNoSave(me, &own);
        if (round_ % 3u == 0) {
            for (const auto& kv : cars) {
                if (kv.second == own && own != 0) { Check(kv.first, own, net); return; }
            }
        }
        if (cars.empty()) return;
        ++turn_; // not on the rounds spent on his own car, or some cars would never get theirs
        auto it = cars.begin();
        std::advance(it, turn_ % cars.size());
        Check(it->first, it->second, net);
        if (nowMs - againMs_ < 1000u || known_.empty()) return;
        againMs_ = nowMs;
        auto again = known_.begin();
        std::advance(again, turn_ % known_.size());
        if (!cars.count(again->first)) known_.erase(again);
        else Send(again->first, again->second, net);
    }

    // Partner. True: text was ours.
    bool OnMessage(const char* text) {
        if (std::strncmp(text, "VDT:", 4) != 0) return false;
        if (known_.size() > 512u) known_.clear();
        uint32_t net = 0;
        Looks looks;
        if (V::Decode(text, net, looks.levels, looks.tank)) known_[net] = looks;
        return true;
    }

    // Partner: brings a copy he does not drive himself up to the real car's dents, over a few steps.
    void Apply(uint32_t nowMs, uint32_t netId, uint32_t model, iv::Vehicle copy, Applied& done) const {
        const auto want = known_.find(netId);
        if (want == known_.end() || nowMs - done.lastMs < 400u) return;
        if (done.car != copy || done.target != want->second.levels) done = {copy, want->second.levels, 0, 0};
        // The game itself makes it leak and burn. A repair comes with the dents undone, by the vehicle snapshots.
        if (V::Tank(iv::GetPetrolTankHealth(copy)) != want->second.tank && !iv::IsCarDead(copy)) {
            iv::SetPetrolTankHealth(copy, V::TankHealth(want->second.tank));
        }
        if (done.tries >= 8u || iv::IsCarDead(copy)) return;
        done.lastMs = nowMs;
        ++done.tries;
        const V::Levels have = Read(copy, model);
        uint32_t body = 0;
        iv::GetCarHealth(copy, &body);
        const float engine = iv::GetEngineHealth(copy);
        if (V::Repaired(done.target, have)) {
            iv::FixCar(copy);
            done.tries = 8u;
            return;
        }
        bool any = false;
        for (int i = 0; i < V::kSpots; ++i) {
            const auto n = static_cast<size_t>(i);
            const float damage = V::Missing(done.target[n], have[n]);
            if (damage <= 0) continue;
            if (!any) iv::SetCarCanBeVisiblyDamaged(copy, true);
            any = true;
            const V::Spot at = Place(model, i);
            iv::DamageCar(copy, at.x, at.y, at.z, damage, 100.0f, true);
        }
        if (!any) { done.tries = 8u; return; }
        iv::SetCarCanBeVisiblyDamaged(copy, false);
        // Only its looks: health comes with the vehicle snapshots.
        if (body != 0) iv::SetCarHealth(copy, body);
        iv::SetEngineHealth(copy, engine);
#ifdef GCIV_PLAYTEST
        GCIV_LOG("VehicleDents: %s try %u, copy had %s", V::Encode(netId, done.target, want->second.tank).c_str(), done.tries, V::Encode(netId, have, 0).c_str());
#endif
    }

    void Reset() { *this = {}; }

private:
    void Check(uint32_t netId, iv::Vehicle car, NetClient& net) {
        if (!iv::DoesVehicleExist(car)) return;
        uint32_t model = 0;
        iv::GetCarModel(car, &model);
        const Looks now{Read(car, model), V::Tank(iv::GetPetrolTankHealth(car))};
        const auto old = known_.find(netId);
        if (old == known_.end() ? now == Looks{} : old->second == now) return;
        known_[netId] = now;
        Send(netId, now, net);
    }

    static void Send(uint32_t netId, const Looks& looks, NetClient& net) {
        CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:%s", V::Encode(netId, looks.levels, looks.tank).c_str());
        net.SendReliable(MsgType::CoopCmd, cmd);
    }

    static V::Spot Place(uint32_t model, int i) {
        Vec3Native low{}, high{};
        iv::GetModelDimensions(model, &low, &high);
        const V::Spot s = V::At(i);
        const float cx = (low.x + high.x) * 0.5f, cy = (low.y + high.y) * 0.5f;
        return {cx + s.x * (high.x - low.x) * 0.5f, cy + s.y * (high.y - low.y) * 0.5f, 0.0f};
    }

    static V::Levels Read(iv::Vehicle car, uint32_t model) {
        V::Levels out{};
        for (int i = 0; i < V::kSpots; ++i) {
            const V::Spot at = Place(model, i);
            Vec3Native d{};
            iv::GetCarDeformationAtPos(car, at.x, at.y, at.z, &d);
            out[static_cast<size_t>(i)] = V::Level(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z));
        }
        return out;
    }

    std::unordered_map<uint32_t, Looks> known_;
    uint32_t lastMs_ = 0, againMs_ = 0, turn_ = 0, round_ = 0;
};

} // namespace gciv
