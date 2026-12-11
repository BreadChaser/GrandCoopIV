#pragma once

// Deep per-entity, door/openability, interior, mission-blip, memory & crash
// telemetry emitter for Grand Coop IV. Streams compact T:* packets over
// CoopCmdKind::BugReport (unreliable) so the server logs them live with ZERO
// server restarts and the external watcher diffs every single detail.

#include "../shared/protocol.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace gciv {
namespace telem {

struct DeepCounters {
    uint32_t modelTimeouts = 0;
    uint32_t spawnFailures = 0;
    uint32_t framesInWindow = 0;
    uint32_t fpsWindowStartMs = 0;
    uint32_t lastFps = 0;
    uint32_t fadeOutStartMs = 0;
    bool     stuckFadeReported = false;
    bool     wasDead = false;
    bool     lowVmemReported = false;
};

inline uint32_t GetAvailVirtualMB() {
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) return 2048u;
    return static_cast<uint32_t>(ms.ullAvailVirtual / (1024ull * 1024ull));
}

inline void SendLine(NetClient& net, float x, float y, float z,
                     uint32_t netId, uint8_t flag, int8_t seat, const char* text) {
    if (!net.IsConnected() || !text || !text[0]) return;
    CoopCmdPayload cmd{};
    cmd.kind      = static_cast<uint8_t>(CoopCmdKind::BugReport);
    cmd.x         = x;
    cmd.y         = y;
    cmd.z         = z;
    cmd.netId     = netId;
    cmd.flag      = flag;
    cmd.seatIndex = seat;
    std::snprintf(cmd.text, sizeof(cmd.text), "%s", text);
    net.SendUnreliable(MsgType::CoopCmd, cmd);
}

inline void EmitEvent(NetClient& net, float x, float y, float z, const char* fmt, ...) {
    if (!net.IsConnected() || !fmt) return;
    char body[56] = {};
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);
    char line[64] = {};
    std::snprintf(line, sizeof(line), "T:EVT %s", body);
    SendLine(net, x, y, z, 0, 0, -2, line);
}

inline void TickFrameStats(DeepCounters& c, uint32_t nowMs, iv::Ped localPed, NetClient& net) {
    ++c.framesInWindow;
    if (c.fpsWindowStartMs == 0) {
        c.fpsWindowStartMs = nowMs;
    } else if (nowMs - c.fpsWindowStartMs >= 1000) {
        uint32_t dtMs = nowMs - c.fpsWindowStartMs;
        c.lastFps = (dtMs > 0) ? (c.framesInWindow * 1000u / dtMs) : 0u;
        c.framesInWindow = 0;
        c.fpsWindowStartMs = nowMs;
    }

    if (!net.IsConnected() || !iv::DoesCharExist(localPed)) return;
    float lx = 0, ly = 0, lz = 0;
    iv::GetCharCoordinates(localPed, &lx, &ly, &lz);

    bool deadNow = iv::IsCharDead(localPed);
    if (deadNow && !c.wasDead) {
        c.wasDead = true;
        EmitEvent(net, lx, ly, lz, "LOCAL_DIED");
    } else if (!deadNow && c.wasDead) {
        c.wasDead = false;
        EmitEvent(net, lx, ly, lz, "LOCAL_RESPAWNED");
    }

    if (!iv::IsScreenFadedIn()) {
        if (c.fadeOutStartMs == 0) {
            c.fadeOutStartMs = nowMs;
            c.stuckFadeReported = false;
        } else if (!c.stuckFadeReported && (nowMs - c.fadeOutStartMs) >= 3500) {
            c.stuckFadeReported = true;
            EmitEvent(net, lx, ly, lz, "STUCK_FADE %ums", static_cast<unsigned>(nowMs - c.fadeOutStartMs));
        }
    } else {
        c.fadeOutStartMs = 0;
        c.stuckFadeReported = false;
    }
}

struct VehSnap {
    uint32_t netId = 0;
    uint32_t model = 0;
    float    x = 0, y = 0, z = 0;
    float    dist = 0;
    uint32_t hp = 0;
    int32_t  engineHp = 1000;
    uint8_t  exists = 0;
    uint8_t  dead = 0;
    uint8_t  hasDrv = 0;
    uint8_t  lockStatus = 0;
    uint8_t  openDoorMask = 0;
    uint8_t  dmgDoorMask = 0;
    uint8_t  isMission = 0;
    uint8_t  sirenOn = 0;
};

struct PedSnap {
    uint32_t netId = 0;
    float    x = 0, y = 0, z = 0;
    float    dist = 0;
    uint32_t hp = 0;
    uint32_t vehNet = 0;
    uint32_t weapon = 0;
    uint8_t  exists = 0;
    uint8_t  dead = 0;
    uint8_t  combat = 0;
    uint8_t  shooting = 0;
};

struct RemSnap {
    uint32_t playerId = 0;
    uint32_t ageMs = 0;
    float    stateX = 0, stateY = 0, stateZ = 0;
    float    distState = 0;
    float    pedErr = -1.0f;
    uint8_t  pedExists = 0;
    uint8_t  pedInCar = 0;
    uint8_t  stateInCar = 0;
    uint32_t stateVehNet = 0;
    uint32_t streamingModel = 0;
    uint32_t flags = 0;
};

struct BlipSnap {
    float    x = 0, y = 0, z = 0;
    uint32_t sprite = 0;
    int32_t  color = 0;
};

inline void FillVehDoorBits(iv::Vehicle v, VehSnap& vs) {
    uint32_t lk = 0;
    iv::GetCarDoorLockStatus(v, &lk);
    vs.lockStatus = static_cast<uint8_t>(lk & 0xFFu);
    uint8_t openMask = 0, dmgMask = 0;
    for (int d = 0; d < 6; ++d) {
        if (iv::IsCarDoorFullyOpen(v, d)) openMask |= static_cast<uint8_t>(1u << d);
        if (iv::IsCarDoorDamaged(v, d))   dmgMask  |= static_cast<uint8_t>(1u << d);
    }
    vs.openDoorMask = openMask;
    vs.dmgDoorMask  = dmgMask;
    vs.isMission    = iv::IsCarAMissionCar(v) ? 1 : 0;
    vs.sirenOn      = iv::IsCarSirenOn(v) ? 1 : 0;
    vs.engineHp     = static_cast<int32_t>(std::lround(iv::GetEngineHealth(v)));
}

inline void EmitFullSnapshot(NetClient& net, iv::Ped localPed, bool isHost,
                             uint32_t localVehNet, int8_t localSeat,
                             bool isCutscene, uint32_t pedPool, uint32_t vehPool,
                             uint32_t syncVehs, uint32_t syncPeds,
                             uint32_t blipCount, uint32_t streamPending,
                             DeepCounters& c,
                             const std::vector<RemSnap>& rems,
                             std::vector<VehSnap>& vehs,
                             std::vector<PedSnap>& peds,
                             const std::vector<BlipSnap>& blips) {
    if (!net.IsConnected() || !iv::DoesCharExist(localPed)) return;

    float lx = 0, ly = 0, lz = 0;
    iv::GetCharCoordinates(localPed, &lx, &ly, &lz);
    uint32_t hp = 0, arm = 0, wanted = 0, hr = 0, mn = 0, weath = 0, interior = 0;
    iv::GetCharHealth(localPed, &hp);
    iv::GetCharArmour(localPed, &arm);
    iv::StoreWantedLevel(iv::GetPlayerId(), &wanted);
    iv::GetTimeOfDay(&hr, &mn);
    iv::GetCurrentWeather(&weath);
    iv::GetInteriorFromChar(localPed, &interior);
    uint32_t fires = iv::GetNumberOfFiresInRange(lx, ly, lz, 50.0f);
    bool ctrlOn = iv::IsPlayerControlOn(iv::GetPlayerId());
    uint32_t radio = iv::IsCharInAnyCar(localPed) ? iv::GetPlayerRadioStationIndex() : 255u;
    uint32_t vmb = GetAvailVirtualMB();

    if (vmb < 950 && !c.lowVmemReported) {
        c.lowVmemReported = true;
        EmitEvent(net, lx, ly, lz, "LOW_VMEM %uMB vp=%u pp=%u", static_cast<unsigned>(vmb),
                  static_cast<unsigned>(vehPool), static_cast<unsigned>(pedPool));
    } else if (vmb >= 1150) {
        c.lowVmemReported = false;
    }

    uint32_t visRems = 0;
    for (const auto& r : rems) {
        if (r.pedExists) ++visRems;
    }

    char buf[64] = {};
    // 1. T:CORE (keep well under 63 chars so vm= is never truncated)
    std::snprintf(buf, sizeof(buf),
                  "T:CORE e=%d h=%u w=%u %02u:%02u we=%u r=%u f=%u p=%u s=%d vm=%u",
                  IVHooks::Instance().GetCurrentEpisodeMemory(),
                  static_cast<unsigned>(std::min<uint32_t>(hp, 999u)),
                  static_cast<unsigned>(std::min<uint32_t>(wanted, 6u)),
                  static_cast<unsigned>(hr % 24u),
                  static_cast<unsigned>(mn % 60u),
                  static_cast<unsigned>(weath & 0xFFu),
                  static_cast<unsigned>(radio & 0xFFu),
                  static_cast<unsigned>(std::min<uint32_t>(c.lastFps, 999u)),
                  static_cast<unsigned>(std::min<uint32_t>(net.GetPingMs(), 9999u)),
                  static_cast<int>(localSeat),
                  static_cast<unsigned>(std::min<uint32_t>(vmb, 9999u)));
    SendLine(net, lx, ly, lz, localVehNet, static_cast<uint8_t>(std::min<uint32_t>(visRems, 255u)), localSeat, buf);

    // 2. T:WLD (<=58 chars worst-case so st= is NEVER truncated past 63 chars)
    std::string cut = IVHooks::Instance().GetCurrentCutsceneName();
    if (cut.size() > 8) cut.resize(8);
    int32_t cash = 0;
    iv::StoreScore(iv::GetPlayerId(), &cash);
    std::snprintf(buf, sizeof(buf),
                  "T:WLD mf=%d%d%d%d i=%u fr=%u p=%u v=%u sv=%u sp=%u b=%u st=%u",
                  iv::GetMissionFlag() ? 1 : 0,
                  isCutscene ? 1 : 0,
                  iv::IsScreenFadedIn() ? 1 : 0,
                  ctrlOn ? 1 : 0,
                  static_cast<unsigned>(interior & 0xFFFFu),
                  static_cast<unsigned>(std::min<uint32_t>(fires, 99u)),
                  static_cast<unsigned>(pedPool),
                  static_cast<unsigned>(vehPool),
                  static_cast<unsigned>(syncVehs),
                  static_cast<unsigned>(syncPeds),
                  static_cast<unsigned>(blipCount),
                  static_cast<unsigned>(streamPending));
    SendLine(net, lx, ly, lz, static_cast<uint32_t>(rems.size()),
             static_cast<uint8_t>(std::min<uint32_t>(visRems, 255u)), isHost ? 1 : 0, buf);

    // 2b. T:STR (streaming counters + armour + cash + cutscene name)
    std::snprintf(buf, sizeof(buf),
                  "T:STR to=%u sf=%u ar=%u $=%d cut=%s",
                  static_cast<unsigned>(c.modelTimeouts),
                  static_cast<unsigned>(c.spawnFailures),
                  static_cast<unsigned>(std::min<uint32_t>(arm, 999u)),
                  static_cast<int>(cash),
                  cut.empty() ? "-" : cut.c_str());
    SendLine(net, lx, ly, lz, 0, 0, 0, buf);

    // 3. T:REM (every remote player)
    for (const auto& r : rems) {
        std::snprintf(buf, sizeof(buf),
                      "T:REM id=%u ag=%u d=%.0f e=%.1f ex=%u iv=%u/%u vn=%u sm=%X",
                      static_cast<unsigned>(r.playerId),
                      static_cast<unsigned>(std::min<uint32_t>(r.ageMs, 99999u)),
                      r.distState,
                      r.pedErr,
                      static_cast<unsigned>(r.pedExists),
                      static_cast<unsigned>(r.pedInCar),
                      static_cast<unsigned>(r.stateInCar),
                      static_cast<unsigned>(r.stateVehNet),
                      static_cast<unsigned>(r.streamingModel & 0xFFFFu));
        SendLine(net, r.stateX, r.stateY, r.stateZ, r.playerId, r.pedExists, 0, buf);
    }

    // 4. T:V (top 4 closest synced vehicles — compact <=60 chars so d= is NEVER truncated, incl. engineHealth eh=)
    std::sort(vehs.begin(), vehs.end(), [](const VehSnap& a, const VehSnap& b) { return a.dist < b.dist; });
    size_t vLimit = std::min<size_t>(vehs.size(), 4u);
    for (size_t i = 0; i < vLimit; ++i) {
        const auto& v = vehs[i];
        int ehClamped = std::max(-999, std::min(1000, static_cast<int>(v.engineHp)));
        std::snprintf(buf, sizeof(buf),
                      "T:V i=%u e=%u h=%u eh=%d dd=%u l=%u o=%X m=%X ms=%u s=%u d=%.0f",
                      static_cast<unsigned>(v.netId),
                      static_cast<unsigned>(v.exists),
                      static_cast<unsigned>(std::min<uint32_t>(v.hp, 9999u)),
                      ehClamped,
                      static_cast<unsigned>(v.dead),
                      static_cast<unsigned>(v.lockStatus),
                      static_cast<unsigned>(v.openDoorMask),
                      static_cast<unsigned>(v.dmgDoorMask),
                      static_cast<unsigned>(v.isMission),
                      static_cast<unsigned>(v.sirenOn),
                      v.dist);
        SendLine(net, v.x, v.y, v.z, v.netId, v.exists, 0, buf);
    }

    // 5. T:P (top 4 closest synced peds WITH weapon, combat, shooting, seat)
    std::sort(peds.begin(), peds.end(), [](const PedSnap& a, const PedSnap& b) { return a.dist < b.dist; });
    size_t pLimit = std::min<size_t>(peds.size(), 4u);
    for (size_t i = 0; i < pLimit; ++i) {
        const auto& p = peds[i];
        std::snprintf(buf, sizeof(buf),
                      "T:P id=%u ex=%u hp=%u dd=%u cm=%u sh=%u wp=%X vn=%u d=%.0f",
                      static_cast<unsigned>(p.netId),
                      static_cast<unsigned>(p.exists),
                      static_cast<unsigned>(std::min<uint32_t>(p.hp, 999u)),
                      static_cast<unsigned>(p.dead),
                      static_cast<unsigned>(p.combat),
                      static_cast<unsigned>(p.shooting),
                      static_cast<unsigned>(p.weapon & 0xFFFFu),
                      static_cast<unsigned>(p.vehNet),
                      p.dist);
        SendLine(net, p.x, p.y, p.z, p.netId, p.exists, 0, buf);
    }

    // 6. T:BLP (top 3 active mission blips on Host & Partner for exact mission-objective diffing)
    size_t bLimit = std::min<size_t>(blips.size(), 3u);
    for (size_t i = 0; i < bLimit; ++i) {
        const auto& b = blips[i];
        std::snprintf(buf, sizeof(buf),
                      "T:BLP i=%u sp=%u co=%d",
                      static_cast<unsigned>(i),
                      static_cast<unsigned>(b.sprite & 0xFFu),
                      static_cast<int>(b.color));
        SendLine(net, b.x, b.y, b.z, static_cast<uint32_t>(i), static_cast<uint8_t>(b.sprite & 0xFFu), 0, buf);
    }
}

} // namespace telem
} // namespace gciv
