#pragma once

#ifdef _WIN32
#include <winsock2.h>
#else
#include <netinet/in.h>
#endif
#include <cmath>
#include <deque>
#include <map>
#include <unordered_set>
#include <vector>

#include "server_config.hpp"
#include "shared/sync_policies.hpp"
#include "shared/reload_policy.hpp"

namespace {

struct EndpointKey {
    uint32_t ip = 0;   // host byte order
    uint16_t port = 0; // host byte order

    bool operator<(const EndpointKey& o) const {
        if (ip != o.ip) return ip < o.ip;
        return port < o.port;
    }
    bool operator==(const EndpointKey& o) const {
        return ip == o.ip && port == o.port;
    }
};

bool isLocalhostIp(uint32_t ipHostOrder) {
    return ((ipHostOrder >> 24) & 0xFFu) == 127u;
}

std::string formatIp(uint32_t ipHostOrder) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                  (ipHostOrder >> 24) & 0xFFu,
                  (ipHostOrder >> 16) & 0xFFu,
                  (ipHostOrder >> 8) & 0xFFu,
                  ipHostOrder & 0xFFu);
    return std::string(buf);
}

struct PendingReliable {
    uint32_t seq = 0;
    std::vector<uint8_t> bytes;
    uint64_t lastSentMs = 0;
    int attempts = 0;
};

struct ClientSession {
    uint32_t id = 0;
    EndpointKey endpoint;
    sockaddr_in addr{};
    std::string username;
    uint8_t episode = 0;
    uint64_t lastSeenMs = 0;
    gciv::reload::Window reload;
    uint32_t helloSeq = 0;
    bool resumed = false;
    uint32_t nextServerSeq = 1;
    uint64_t playerStateMs = 0;
    gciv::policy::LatestSequence playerStateSequence;
    gciv::PlayerStatePayload playerState{};
    gciv::policy::LatestSequence missionCameraSequence;
    gciv::policy::LatestSequence cutsceneEventSequence;
    std::vector<PendingReliable> pendingReliable;

    std::deque<uint32_t> seenSeqOrder;
    std::unordered_set<uint32_t> seenSeqSet;

    bool hasActiveProfile = false;
    gciv::CharProfilePayload activeProfile = makeDefaultProfile();
    gciv::policy::Loadout loadout;          // saved Partner weapons (see shared/loadout_codec.hpp)
    gciv::policy::LoadoutAssembler loadoutAsm;
    bool hasLoadout = false;
    uint32_t loadoutSet = 0;

    struct TelemetrySnap {
        bool valid = false;
        uint64_t recvMs = 0;
        float x = 0, y = 0, z = 0;
        uint32_t vehNet = 0;
        int8_t seat = -2;
        uint32_t visRemotes = 0;
        uint32_t totalRemotes = 0;
        int ep = 0;
        unsigned hp = 0, wanted = 0, hr = 0, mn = 0, weather = 0;
        int mission = 0, cutscene = 0;
        unsigned pedPool = 0, vehPool = 0, syncVehs = 0, syncPeds = 0;
        uint32_t invisHostStreak = 0;
        uint32_t invisPartnerStreak = 0;
        uint32_t wantedDiffStreak = 0;
        uint32_t weatherDiffStreak = 0;
        uint32_t timeDiffStreak = 0;
        uint32_t cutsceneDiffStreak = 0;
        uint32_t vehStallStreak = 0;
        uint32_t pedStallStreak = 0;
    };
    TelemetrySnap telem{};

    bool recordReliableSeq(uint32_t seq) {
        if (seenSeqSet.find(seq) != seenSeqSet.end()) {
            return false;
        }
        seenSeqSet.insert(seq);
        seenSeqOrder.push_back(seq);
        static constexpr size_t MAX_SEEN = 256;
        while (seenSeqOrder.size() > MAX_SEEN) {
            seenSeqSet.erase(seenSeqOrder.front());
            seenSeqOrder.pop_front();
        }
        return true;
    }
};

void tickSyncDiff(uint64_t now, std::map<uint32_t, ClientSession>& clients, uint32_t hostId) {
    if (clients.size() < 2 || hostId == 0) return;
    auto hostIt = clients.find(hostId);
    if (hostIt == clients.end()) return;
    const auto& h = hostIt->second.telem;
    if (!h.valid || (now - h.recvMs) > 15000) return;

    for (auto& kv : clients) {
        if (kv.first == hostId) continue;
        auto& p = kv.second.telem;
        if (!p.valid || (now - p.recvMs) > 15000) continue;

        float dx = h.x - p.x, dy = h.y - p.y, dz = h.z - p.z;
        float dist = std::sqrt(dx * dx + dy * dy + dz * dz);

        int hMin = static_cast<int>((h.hr % 24u) * 60u + (h.mn % 60u));
        int pMin = static_cast<int>((p.hr % 24u) * 60u + (p.mn % 60u));
        int timeDiff = std::abs(hMin - pMin);
        if (timeDiff > 720) timeDiff = 1440 - timeDiff;

        p.invisHostStreak    = (dist <= 180.0f && h.visRemotes < h.totalRemotes) ? (p.invisHostStreak + 1) : 0;
        p.invisPartnerStreak = (dist <= 180.0f && p.visRemotes < p.totalRemotes) ? (p.invisPartnerStreak + 1) : 0;
        p.wantedDiffStreak   = (!h.cutscene && !p.cutscene && h.wanted != p.wanted) ? (p.wantedDiffStreak + 1) : 0;
        p.weatherDiffStreak  = (h.weather != p.weather) ? (p.weatherDiffStreak + 1) : 0;
        p.timeDiffStreak     = (timeDiff > 15) ? (p.timeDiffStreak + 1) : 0;
        p.cutsceneDiffStreak = (h.cutscene != p.cutscene) ? (p.cutsceneDiffStreak + 1) : 0;
        p.vehStallStreak     = (h.syncVehs >= 4 && p.syncVehs == 0) ? (p.vehStallStreak + 1) : 0;
        p.pedStallStreak     = (h.syncPeds >= 4 && p.syncPeds == 0) ? (p.pedStallStreak + 1) : 0;

        std::string flags;
        auto addFlag = [&](const std::string& f) {
            if (!flags.empty()) flags += ",";
            flags += f;
        };
        if (p.invisHostStreak >= 2)    addFlag("HOST_CANT_SEE_PARTNER");
        if (p.invisPartnerStreak >= 2) addFlag("PARTNER_CANT_SEE_HOST");
        if (p.wantedDiffStreak >= 2)   addFlag("WANTED_DIFF");
        if (p.weatherDiffStreak >= 2)  addFlag("WEATHER_DIFF");
        if (p.timeDiffStreak >= 2)     addFlag("TIME_DIFF");
        if (p.cutsceneDiffStreak >= 2) addFlag("CUTSCENE_DIFF");
        if (h.ep != p.ep)              addFlag("EPISODE_DIFF");
        if (p.vehStallStreak >= 2)     addFlag("VEH_SYNC_STALL");
        if (p.pedStallStreak >= 2)     addFlag("PED_SYNC_STALL");
        if (h.vehPool >= 95 || h.pedPool >= 95 || p.vehPool >= 95 || p.pedPool >= 95) addFlag("POOL_SPIKE");
        if (dist < 8.0f && h.vehNet != 0 && p.vehNet != 0 && h.vehNet != p.vehNet) addFlag("CAR_NET_DIFF");

        std::printf("[GrandCoopIV] [SYNC DIFF] dist=%.1fm H'%s'(%.0f,%.0f,%.0f w=%u %02u:%02u we=%u m=%d c=%d v=%u/%u p=%u/%u vis=%u/%u car=%u) P'%s'(%.0f,%.0f,%.0f w=%u %02u:%02u we=%u m=%d c=%d v=%u/%u p=%u/%u vis=%u/%u car=%u)%s%s%s\n",
                    dist,
                    hostIt->second.username.c_str(),
                    h.x, h.y, h.z, h.wanted, h.hr, h.mn, h.weather, h.mission, h.cutscene,
                    h.syncVehs, h.vehPool, h.syncPeds, h.pedPool, h.visRemotes, h.totalRemotes, h.vehNet,
                    kv.second.username.c_str(),
                    p.x, p.y, p.z, p.wanted, p.hr, p.mn, p.weather, p.mission, p.cutscene,
                    p.syncVehs, p.vehPool, p.syncPeds, p.pedPool, p.visRemotes, p.totalRemotes, p.vehNet,
                    flags.empty() ? "" : " [DESYNC: ",
                    flags.c_str(),
                    flags.empty() ? "" : "]");
        std::fflush(stdout);
    }
}

} // namespace
