#pragma once
// Dev telemetry: why did the mission end? While a mission runs, the Host remembers who was in
// the player's group (the story buddy, e.g. Little Jacob) and the nearest scripted peds; when the
// mission flag drops, that last snapshot is logged, because by then the script has already
// released its peds. Compiled only with GCIV_DEV_TELEMETRY.
#if defined(GCIV_DEV_TELEMETRY)

#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "world_env_helpers.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace gciv {

class MissionEndTrace {
public:
    struct Entry {
        uint32_t model = 0;
        uint32_t hp = 0;
        float dist = 0;
        bool dead = false;
        bool group = false;
        bool combat = false;
        uint32_t weapon = 0;
    };

    void Sample(uint32_t nowMs, iv::Ped local, bool hostHasRemotePeds) {
        if (nowMs - lastMs_ < 500u) return;
        lastMs_ = nowMs;
        if (!iv::DoesCharExist(local)) return;
        (void)hostHasRemotePeds;
        uint32_t group = 0;
        iv::GetPlayerGroup(iv::GetPlayerId(), &group);
        float mx = 0, my = 0, mz = 0;
        iv::GetCharCoordinates(local, &mx, &my, &mz);
        iv::GetCharHealth(local, &hostHp_);
        hostInCar_ = iv::IsCharInAnyCar(local);
        std::vector<iv::Ped> all;
        iv::GetAllPedHandles(all);
        std::vector<Entry> now;
        for (iv::Ped p : all) {
            if (p == local || !iv::DoesCharExist(p)) continue;
            const bool grp = iv::IsGroupMember(p, group);
            if (!grp && IVHooks::Instance().IsPedAmbient(p)) continue;
            Entry e;
            float x = 0, y = 0, z = 0;
            iv::GetCharCoordinates(p, &x, &y, &z);
            e.dist = Math::Dist3D(mx, my, mz, x, y, z);
            if (!grp && e.dist > 60.0f) continue;
            iv::GetCharModel(p, &e.model);
            iv::GetCharHealth(p, &e.hp);
            e.dead = iv::IsCharDead(p);
            e.group = grp;
            e.combat = iv::IsPedInCombat(p);
            iv::GetCurrentCharWeapon(p, &e.weapon);
            now.push_back(e);
        }
        std::sort(now.begin(), now.end(), [](const Entry& a, const Entry& b) {
            return a.group != b.group ? a.group : a.dist < b.dist;
        });
        if (now.size() > 8) now.resize(8);
        last_ = std::move(now);
        lastPos_[0] = mx; lastPos_[1] = my; lastPos_[2] = mz;
        have_ = true;
    }

    void LogOnEnd(uint32_t localHp, bool localDead) const {
        if (!have_) return;
        GCIV_LOG("MissionEnd: now host hp=%u dead=%d | last sample host hp=%u inCar=%d at (%.1f,%.1f,%.1f), %u scripted ped(s)",
                 localHp, localDead ? 1 : 0, hostHp_, hostInCar_ ? 1 : 0, lastPos_[0], lastPos_[1], lastPos_[2],
                 static_cast<unsigned>(last_.size()));
        for (const Entry& e : last_) {
            GCIV_LOG("MissionEnd:   %s model=0x%08X hp=%u dead=%d dist=%.1f combat=%d weapon=%u",
                     e.group ? "GROUP" : "ped  ", e.model, e.hp, e.dead ? 1 : 0, e.dist, e.combat ? 1 : 0, e.weapon);
        }
    }

private:
    uint32_t lastMs_ = 0;
    uint32_t hostHp_ = 0;
    bool hostInCar_ = false;
    bool have_ = false;
    float lastPos_[3] = {};
    std::vector<Entry> last_;
};

} // namespace gciv

#endif // GCIV_DEV_TELEMETRY
