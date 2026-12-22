#pragma once

#include "iv_natives.hpp"
#include "net_client.hpp"
#include "../shared/vehicle_extras_policy.hpp"

#include <unordered_map>
#include <vector>

namespace gciv {

// Optional parts and paint scheme of the Host's vehicles (VehicleExtras).
class VehicleExtrasSync {
public:
    // Host: new or changed vehicles at once, a few per message; then all of them again and again, slowly, for
    // a Partner who joined or reloaded meanwhile.
    void TickHost(uint32_t nowMs, const std::unordered_map<uint32_t, iv::Vehicle>& cars, NetClient& net) {
        using V = policy::VehicleExtras;
        if (nowMs - lastMs_ < 200u) return;
        lastMs_ = nowMs;
        std::vector<V> send;
        for (const auto& kv : cars) {
            if (send.size() == V::kPerMessage) break;
            if (!iv::DoesVehicleExist(kv.second)) continue;
            const V now = Read(kv.first, kv.second);
            const auto old = known_.find(kv.first);
            if (old != known_.end() && old->second.Same(now)) continue;
            known_[kv.first] = now;
            send.push_back(now);
        }
        if (send.empty() && nowMs - againMs_ >= 1000u) {
            againMs_ = nowMs;
            for (auto it = known_.begin(); it != known_.end();) it = cars.count(it->first) ? std::next(it) : known_.erase(it);
            if (!known_.empty()) {
                auto it = known_.begin();
                std::advance(it, turn_ % known_.size());
                for (; it != known_.end() && send.size() < V::kPerMessage; ++it, ++turn_) send.push_back(it->second);
            }
        }
        if (send.empty()) return;
        CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:%s", V::Encode(send).c_str());
        net.SendReliable(MsgType::CoopCmd, cmd);
    }

    // Partner. True: text was ours.
    bool OnMessage(const char* text) {
        if (std::strncmp(text, "VXT:", 4) != 0) return false;
        if (known_.size() > 512u) known_.clear(); // long gone; the Host repeats the present ones
        for (const auto& v : policy::VehicleExtras::Decode(text)) known_[v.netId] = v;
        return true;
    }

    // Partner: whenever a copy exists; does something only for a new copy or a changed original.
    void Apply(uint32_t netId, iv::Vehicle copy, iv::Vehicle& doneFor, policy::VehicleExtras& done) const {
        const auto want = known_.find(netId);
        if (want == known_.end() || (doneFor == copy && done.Same(want->second))) return;
        doneFor = copy;
        done = want->second;
        const auto have = Read(netId, copy);
        for (int part = 1; part <= policy::VehicleExtras::kParts; ++part) {
            const uint16_t bit = static_cast<uint16_t>(1u << part);
            if ((have.parts ^ done.parts) & bit) iv::TurnOffVehicleExtra(copy, part, (done.parts & bit) == 0);
        }
        if (done.paint >= 0 && have.paint != done.paint) iv::SetCarLivery(copy, done.paint);
#ifdef GCIV_PLAYTEST
        const auto now = Read(netId, copy);
        if (!now.Same(have)) GCIV_LOG("VehicleExtras: net=%u parts %X->%X paint %d->%d%s", netId, have.parts, now.parts, have.paint,
                                      now.paint, now.Same(done) ? "" : " (NOT as on the Host)");
#endif
    }

    void Reset() { *this = {}; }

private:
    static policy::VehicleExtras Read(uint32_t netId, iv::Vehicle car) {
        policy::VehicleExtras v;
        v.netId = netId;
        for (int part = 1; part <= policy::VehicleExtras::kParts; ++part) {
            if (iv::IsVehicleExtraTurnedOn(car, part)) v.parts = static_cast<uint16_t>(v.parts | (1u << part));
        }
        int32_t paint = -1;
        iv::GetCarLivery(car, &paint);
        v.paint = paint >= 0 && paint < 32 ? paint : -1;
        return v;
    }

    std::unordered_map<uint32_t, policy::VehicleExtras> known_;
    uint32_t lastMs_ = 0, againMs_ = 0;
    size_t turn_ = 0;
};

} // namespace gciv
