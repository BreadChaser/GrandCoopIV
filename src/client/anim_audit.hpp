#pragma once

#include "deep_telemetry.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "remote_player_sync.hpp"
#include "../shared/anim_audit_policy.hpp"

#include <cmath>
#include <unordered_map>

namespace gciv {

// Watches every other player's copy on this screen and reports, as "ANIM" events in the server
// log, when it does not do what the real player is doing (standing while they run, outside the
// car they drive, not crouching, stuck falling...).
class AnimAudit {
public:
    void Tick(uint32_t nowMs, NetClient& net, const std::unordered_map<uint32_t, RemotePlayer>& players,
              float lx, float ly, float lz) {
        if (nowMs - lastMs_ < 100u) return;
        lastMs_ = nowMs;
#ifdef GCIV_PLAYTEST
        const iv::Ped me = iv::GetLocalPlayerPed();
        if (iv::DoesCharExist(me) && iv::IsCharSittingInAnyCar(me)) {
            iv::Vehicle mine = 0;
            iv::StoreCarCharIsInNoSave(me, &mine);
            float speed = 0;
            iv::GetCarSpeed(mine, &speed);
            if (speed > 0.5f) GCIV_LOG("MyCar: speed=%.1f z=%.2f wheels=%d", speed, lz, iv::IsVehicleOnAllWheels(mine) ? 1 : 0);
        }
#endif
        using P = policy::AnimAuditPolicy;
        for (auto it = audits_.begin(); it != audits_.end();) {
            const auto rp = players.find(it->first);
            if (rp == players.end() || rp->second.ped != it->second.ped) it = audits_.erase(it);
            else ++it;
        }
        for (const auto& kv : players) {
            const RemotePlayer& rp = kv.second;
            if (!rp.hasState || !iv::DoesCharExist(rp.ped)) continue;
            const auto& st = rp.state;
            if (st.flags & PF_IN_CUTSCENE) continue;
            if (std::hypot(st.posX - lx, st.posY - ly) > 80.0f) continue;
            Entry& e = audits_[kv.first];
            if (e.ped != rp.ped) e = Entry{rp.ped, {}, rp.snapCount};
            // A teleport correction is exactly what players see as a jump forward.
            if (rp.snapCount != e.snaps && nowMs - e.snapReportMs >= 2000u) {
                telem::EmitEvent(net, lx, ly, lz, "ANIM id=%u snap x%u %.1fm", kv.first,
                                 rp.snapCount - e.snaps, rp.lastSnapDist);
                GCIV_LOG("AnimAudit: id=%u teleported %u time(s), last %.1f m off", kv.first,
                         rp.snapCount - e.snaps, rp.lastSnapDist);
                e.snaps = rp.snapCount;
                e.snapReportMs = nowMs ? nowMs : 1u;
            }

            float vx = 0, vy = 0, vz = 0;
            iv::GetCharVelocity(rp.ped, &vx, &vy, &vz);
            P::Observed seen{iv::IsCharInAnyCar(rp.ped), iv::IsCharDucking(rp.ped), iv::IsCharInAir(rp.ped),
                             iv::IsPedInCover(rp.ped), iv::IsPedRagdoll(rp.ped), iv::IsCharDead(rp.ped),
                             std::hypot(vx, vy)};
#ifdef GCIV_PLAYTEST
            float px = 0, py = 0, pz = 0;
            iv::GetCharCoordinates(rp.ped, &px, &py, &pz);
            float ph = 0;
            iv::GetCharHeading(rp.ped, &ph);
            const float real = std::hypot(st.velX, st.velY);
            if (real > 0.3f || seen.speed > 0.3f || seen.ragdoll) {
                GCIV_LOG("Motion: id=%u real=%.1f copy=%.1f off=%.2f mode=%u mult=%.2f rag=%d/%d hd=%.0f/%.0f orders=%u d=(%.1f,%.1f) f=%X", kv.first, real,
                         seen.speed, std::hypot(px - st.posX, py - st.posY), rp.lastWalkMode, rp.moveMult,
                         (st.flags & PF_RAGDOLL) ? 1 : 0, seen.ragdoll ? 1 : 0, st.heading, ph, rp.walkOrders,
                         px - st.posX, py - st.posY, st.flags);
            }
#endif
            if (seen.inCar) {
                iv::Vehicle car = 0;
                iv::StoreCarCharIsInNoSave(rp.ped, &car);
                seen.carOnWheels = !iv::DoesVehicleExist(car) || iv::IsVehicleOnAllWheels(car);
            }
            P::Event events[P::kChannels];
            const uint8_t want = P::Wanted(st.flags, std::hypot(st.velX, st.velY));
            const int n = P::Update(e.state, want, P::Settle(st.flags, want, P::Got(seen)), nowMs, events);
            for (int i = 0; i < n; ++i) {
                const auto& ev = events[i];
                telem::EmitEvent(net, lx, ly, lz, "ANIM id=%u %s w=%d %ums%s", kv.first, P::Name(ev.channel),
                                 ev.wanted ? 1 : 0, ev.ms, ev.ongoing ? " stuck" : "");
                GCIV_LOG("AnimAudit: id=%u %s want=%d for %ums%s", kv.first, P::Name(ev.channel),
                         ev.wanted ? 1 : 0, ev.ms, ev.ongoing ? " (ongoing)" : "");
            }
        }
    }

    void Reset() { audits_.clear(); }

private:
    struct Entry {
        iv::Ped ped = 0;
        policy::AnimAuditPolicy::State state{};
        uint32_t snaps = 0;
        uint32_t snapReportMs = 0;
    };
    std::unordered_map<uint32_t, Entry> audits_;
    uint32_t lastMs_ = 0;
};

} // namespace gciv
