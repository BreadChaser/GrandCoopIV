#include "shared/protocol.hpp"
#include "shared/player_damage_policy.hpp"
#include "shared/cutscene_policy.hpp"
#include "shared/loadout_codec.hpp"
#include "shared/scripted_camera_policy.hpp"
#include "shared/sync_policies.hpp"

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
  #include <direct.h>
  #include <sys/stat.h>
  #ifndef SIO_UDP_CONNRESET
    #define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
  #endif
#else
  #include <arpa/inet.h>
  #include <errno.h>
  #include <fcntl.h>
  #include <netinet/in.h>
  #include <sys/select.h>
  #include <sys/socket.h>
  #include <sys/stat.h>
  #include <sys/types.h>
  #include <unistd.h>
#endif

#include <algorithm>
#include <cmath>
#include <cctype>
#include <chrono>
#include <cinttypes>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

#ifdef _WIN32
using SocketHandle = SOCKET;
static constexpr SocketHandle INVALID_SOCK = INVALID_SOCKET;
inline void closeSocket(SocketHandle s) {
    if (s != INVALID_SOCKET) {
        closesocket(s);
    }
}
inline bool isWouldBlock() {
    int err = WSAGetLastError();
    return err == WSAEWOULDBLOCK;
}
inline bool isConnReset() {
    return WSAGetLastError() == WSAECONNRESET;
}
inline void makeDir(const char* path) {
    _mkdir(path);
}
#else
using SocketHandle = int;
static constexpr SocketHandle INVALID_SOCK = -1;
inline void closeSocket(SocketHandle s) {
    if (s >= 0) {
        close(s);
    }
}
inline bool isWouldBlock() {
    return errno == EAGAIN || errno == EWOULDBLOCK;
}
inline bool isConnReset() {
    return false;
}
inline void makeDir(const char* path) {
    mkdir(path, 0755);
}
#endif

static volatile sig_atomic_t g_running = 1;

void handleSignal(int) {
    g_running = 0;
}

uint64_t nowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string toLower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool equalsIgnoreCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool parseBool(const std::string& v, bool fallback) {
    std::string l = toLower(trim(v));
    if (l == "1" || l == "true" || l == "yes" || l == "on") return true;
    if (l == "0" || l == "false" || l == "no" || l == "off") return false;
    return fallback;
}

template <size_t N>
void copyFixedString(char (&dst)[N], const std::string& src) {
    std::memset(dst, 0, N);
    if (N == 0) return;
    size_t n = std::min(src.size(), N - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

template <size_t N>
std::string readFixedString(const char (&src)[N]) {
    size_t len = 0;
    while (len < N && src[len] != '\0') {
        ++len;
    }
    return std::string(src, len);
}

std::string sanitizeDisplayText(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 32 && uc != 127) {
            out.push_back(c);
        }
    }
    return trim(out);
}

std::string sanitizeUsernameForFile(const std::string& username) {
    std::string out;
    out.reserve(username.size());
    for (char c : username) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) || c == '_' || c == '-') {
            out.push_back(c);
        }
    }
    if (out.empty()) {
        return "player";
    }
    return out;
}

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

std::string getExecutableDir() {
#ifdef _WIN32
    char pathBuf[MAX_PATH];
    DWORD len = GetModuleFileNameA(nullptr, pathBuf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return "";
    }
    std::string full(pathBuf, len);
    size_t sep = full.find_last_of("\\/");
    if (sep == std::string::npos) {
        return "";
    }
    return full.substr(0, sep);
#else
    char pathBuf[4096];
    ssize_t len = readlink("/proc/self/exe", pathBuf, sizeof(pathBuf) - 1);
    if (len <= 0) {
        return "";
    }
    std::string full(pathBuf, static_cast<size_t>(len));
    size_t sep = full.find_last_of('/');
    if (sep == std::string::npos) {
        return "";
    }
    return full.substr(0, sep);
#endif
}

bool isAbsolutePath(const std::string& p) {
    if (p.empty()) return false;
    if (p[0] == '/' || p[0] == '\\') return true;
    if (p.size() >= 2 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':') {
        return true;
    }
    return false;
}

struct FileStatInfo {
    bool exists = false;
    uint64_t size = 0;
    int64_t mtimeSec = 0;
    int64_t mtimeNsec = 0;
};

FileStatInfo statFile(const std::string& path) {
    FileStatInfo info{};
    if (path.empty()) return info;
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) {
        return info;
    }
#ifdef _WIN32
    if ((st.st_mode & _S_IFREG) == 0) {
        return info;
    }
#else
    if (!S_ISREG(st.st_mode)) {
        return info;
    }
#endif
    info.exists = true;
    info.size = (st.st_size > 0) ? static_cast<uint64_t>(st.st_size) : 0;
    info.mtimeSec = static_cast<int64_t>(st.st_mtime);
#if !defined(_WIN32) && defined(__linux__)
    info.mtimeNsec = static_cast<int64_t>(st.st_mtim.tv_nsec);
#else
    info.mtimeNsec = 0;
#endif
    return info;
}

bool readPayloadFileBytes(const std::string& path, std::vector<uint8_t>& outBytes) {
    static constexpr std::streamoff MIN_PAYLOAD_BYTES = 1024;
    static constexpr std::streamoff MAX_PAYLOAD_BYTES = 64 * 1024 * 1024;

    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return false;
    }
    std::streamoff fileSize = in.tellg();
    if (fileSize <= MIN_PAYLOAD_BYTES || fileSize > MAX_PAYLOAD_BYTES) {
        return false;
    }
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(fileSize));
    if (!in.read(reinterpret_cast<char*>(buf.data()), fileSize)) {
        return false;
    }
    outBytes = std::move(buf);
    return true;
}

struct ServerConfig {
    uint16_t port = gciv::DEFAULT_PORT;
    uint8_t maxPlayers = 8;
    std::string serverName = "Grand Coop IV Server";
    std::string hostUsername;
    bool preferLocalhostHost = true;
    bool autoAssignFirstHost = true;
    bool allowLiveHostSwap = true;
    bool friendlyFire = true;
    bool debugTelemetry = false;
    std::string clientPayloadPath = "client/GrandCoopIV.Client.dll";
};

void writeDefaultConfig(const std::string& path, const ServerConfig& cfg) {
    std::ofstream out(path, std::ios::out | std::ios::trunc);
    if (!out.is_open()) {
        std::fprintf(stderr, "[GrandCoopIV] Warning: could not create %s\n", path.c_str());
        return;
    }
    out << "; Grand Coop IV Dedicated Server Configuration\n"
        << "[Server]\n"
        << "Port=" << cfg.port << "\n"
        << "MaxPlayers=" << static_cast<int>(cfg.maxPlayers) << "\n"
        << "ServerName=" << cfg.serverName << "\n"
        << "HostUsername=" << cfg.hostUsername << "\n"
        << "PreferLocalhostHost=" << (cfg.preferLocalhostHost ? "true" : "false") << "\n"
        << "AutoAssignFirstHost=" << (cfg.autoAssignFirstHost ? "true" : "false") << "\n"
        << "AllowLiveHostSwap=" << (cfg.allowLiveHostSwap ? "true" : "false") << "\n"
        << "friendly_fire=" << (cfg.friendlyFire ? "true" : "false") << "\n"
        << "DebugTelemetry=" << (cfg.debugTelemetry ? "true" : "false") << "\n"
        << "ClientPayloadPath=" << cfg.clientPayloadPath << "\n";
}

ServerConfig loadOrCreateConfig(const std::string& path) {
    ServerConfig cfg;
    std::ifstream in(path);
    if (!in.is_open()) {
        writeDefaultConfig(path, cfg);
        std::printf("[GrandCoopIV] Created default config: %s\n", path.c_str());
        return cfg;
    }

    std::string line;
    while (std::getline(in, line)) {
        std::string t = trim(line);
        if (t.empty() || t[0] == ';' || t[0] == '#' || t[0] == '[') {
            continue;
        }
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string key = toLower(trim(t.substr(0, eq)));
        std::string val = trim(t.substr(eq + 1));

        if (key == "port") {
            long p = std::strtol(val.c_str(), nullptr, 10);
            if (p >= 1 && p <= 65535) cfg.port = static_cast<uint16_t>(p);
        } else if (key == "maxplayers") {
            long m = std::strtol(val.c_str(), nullptr, 10);
            if (m < 1) m = 1;
            if (m > 32) m = 32;
            cfg.maxPlayers = static_cast<uint8_t>(m);
        } else if (key == "servername") {
            if (!val.empty()) cfg.serverName = val;
        } else if (key == "hostusername") {
            cfg.hostUsername = val;
        } else if (key == "preferlocalhosthost") {
            cfg.preferLocalhostHost = parseBool(val, cfg.preferLocalhostHost);
        } else if (key == "autoassignfirsthost") {
            cfg.autoAssignFirstHost = parseBool(val, cfg.autoAssignFirstHost);
        } else if (key == "allowlivehostswap") {
            cfg.allowLiveHostSwap = parseBool(val, cfg.allowLiveHostSwap);
        } else if (key == "friendly_fire") {
            cfg.friendlyFire = parseBool(val, cfg.friendlyFire);
        } else if (key == "debugtelemetry") {
            cfg.debugTelemetry = parseBool(val, cfg.debugTelemetry);
        } else if (key == "clientpayloadpath") {
            if (!val.empty()) cfg.clientPayloadPath = val;
        }
    }
    return cfg;
}

gciv::CharProfilePayload makeDefaultProfile() {
    gciv::CharProfilePayload p{};
    p.playerId = 0;
    // Default to the Liberty City MP character so brand-new Partners do not
    // clone the Host's story protagonist. The Host keeps the story model via
    // the client-side CharStudio.
    p.enabled = 1;
    p.gender = 0;
    for (int i = 0; i < 3; ++i) {
        p.propDraw[i] = -1;
    }
    return p;
}

// Writes profiles/<user>.ini: [CharProfile] when the player has an outfit, [Weapons] when the
// server holds a saved loadout. Each part is kept when only the other one changes.
bool saveProfileToDisk(const std::string& username, const gciv::CharProfilePayload* profile,
                       const gciv::policy::Loadout* loadout) {
    makeDir("profiles");
    std::string safe = sanitizeUsernameForFile(username);
    std::string path = "profiles/" + safe + ".ini";
    std::ofstream out(path, std::ios::out | std::ios::trunc);
    if (!out.is_open()) {
        std::fprintf(stderr, "[GrandCoopIV] Failed to save profile: %s\n", path.c_str());
        return false;
    }

    if (loadout) out << gciv::policy::LoadoutIni::Serialize(*loadout);
    if (!profile) return true;
    const gciv::CharProfilePayload& p = *profile;
    out << "[CharProfile]\n";
    out << "enabled=" << static_cast<int>(p.enabled ? 1 : 0) << "\n";
    out << "gender=" << static_cast<int>(p.gender ? 1 : 0) << "\n";

    out << "compDraw=";
    for (int i = 0; i < 11; ++i) {
        if (i > 0) out << ",";
        out << static_cast<int>(p.compDraw[i]);
    }
    out << "\n";

    out << "compTex=";
    for (int i = 0; i < 11; ++i) {
        if (i > 0) out << ",";
        out << static_cast<int>(p.compTex[i]);
    }
    out << "\n";

    out << "propDraw=";
    for (int i = 0; i < 3; ++i) {
        if (i > 0) out << ",";
        out << static_cast<int>(p.propDraw[i]);
    }
    out << "\n";

    out << "propTex=";
    for (int i = 0; i < 3; ++i) {
        if (i > 0) out << ",";
        out << static_cast<int>(p.propTex[i]);
    }
    out << "\n";
    return true;
}

template <typename T, size_t N>
void parseIntList(const std::string& val, T (&arr)[N], int minVal, int maxVal) {
    std::stringstream ss(val);
    std::string item;
    size_t idx = 0;
    while (idx < N && std::getline(ss, item, ',')) {
        long n = std::strtol(trim(item).c_str(), nullptr, 10);
        if (n < minVal) n = minVal;
        if (n > maxVal) n = maxVal;
        arr[idx++] = static_cast<T>(n);
    }
}

bool loadProfileFromDisk(const std::string& username, gciv::CharProfilePayload& out) {
    std::string safe = sanitizeUsernameForFile(username);
    std::string path = "profiles/" + safe + ".ini";
    std::ifstream in(path);
    if (!in.is_open()) {
        return false;
    }

    out = makeDefaultProfile();
    bool sawProfile = false;
    std::string line;
    while (std::getline(in, line)) {
        std::string t = trim(line);
        if (!t.empty() && t[0] == '[') sawProfile = sawProfile || toLower(t) == "[charprofile]";
        if (t.empty() || t[0] == ';' || t[0] == '#' || t[0] == '[') continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string key = toLower(trim(t.substr(0, eq)));
        std::string val = trim(t.substr(eq + 1));

        if (key == "enabled") {
            out.enabled = parseBool(val, false) ? 1 : 0;
        } else if (key == "gender") {
            long g = std::strtol(val.c_str(), nullptr, 10);
            out.gender = (g != 0) ? 1 : 0;
        } else if (key == "compdraw") {
            parseIntList(val, out.compDraw, 0, 255);
        } else if (key == "comptex") {
            parseIntList(val, out.compTex, 0, 255);
        } else if (key == "propdraw") {
            parseIntList(val, out.propDraw, -1, 127);
        } else if (key == "proptex") {
            parseIntList(val, out.propTex, 0, 255);
        }
    }
    return sawProfile; // a file with only [Weapons] holds no outfit
}

bool loadLoadoutFromDisk(const std::string& username, gciv::policy::Loadout& out) {
    std::ifstream in("profiles/" + sanitizeUsernameForFile(username) + ".ini");
    if (!in.is_open()) return false;
    std::stringstream ss;
    ss << in.rdbuf();
    return gciv::policy::LoadoutIni::Parse(ss.str(), out);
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

class CoopServer {
public:
    static constexpr uint64_t RELIABLE_RETRY_MS = 150;
    static constexpr int RELIABLE_MAX_ATTEMPTS = 10;
    static constexpr uint64_t HEARTBEAT_TIMEOUT_MS = 45000;
    static constexpr uint64_t PAYLOAD_WATCH_INTERVAL_MS = 2000;
    static constexpr uint64_t SYNC_DIFF_INTERVAL_MS = 5000;
    static constexpr uint16_t PAYLOAD_MAX_BURST = 16;

    explicit CoopServer(const ServerConfig& cfg) : config_(cfg) {}

    bool start() {
#ifdef _WIN32
        WSADATA wsaData{};
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
            std::fprintf(stderr, "[GrandCoopIV] WSAStartup failed.\n");
            return false;
        }
        wsaInitialized_ = true;
#endif
        sock_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock_ == INVALID_SOCK) {
            std::fprintf(stderr, "[GrandCoopIV] Failed to create UDP socket.\n");
            return false;
        }

        int reuse = 1;
        setsockopt(sock_, SOL_SOCKET, SO_REUSEADDR,
                   reinterpret_cast<const char*>(&reuse), sizeof(reuse));
        int bufSize = 256 * 1024;
        setsockopt(sock_, SOL_SOCKET, SO_SNDBUF,
                   reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));
        setsockopt(sock_, SOL_SOCKET, SO_RCVBUF,
                   reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));

#ifdef _WIN32
        u_long nonBlocking = 1;
        ioctlsocket(sock_, FIONBIO, &nonBlocking);
        BOOL newBehavior = FALSE;
        DWORD bytesReturned = 0;
        WSAIoctl(sock_, SIO_UDP_CONNRESET, &newBehavior, sizeof(newBehavior),
                 nullptr, 0, &bytesReturned, nullptr, nullptr);
#else
        int flags = fcntl(sock_, F_GETFL, 0);
        if (flags >= 0) {
            fcntl(sock_, F_SETFL, flags | O_NONBLOCK);
        }
#endif

        sockaddr_in bindAddr{};
        bindAddr.sin_family = AF_INET;
        bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
        bindAddr.sin_port = htons(config_.port);

        if (bind(sock_, reinterpret_cast<const sockaddr*>(&bindAddr), sizeof(bindAddr)) != 0) {
            std::fprintf(stderr, "[GrandCoopIV] Failed to bind UDP port %u.\n",
                         static_cast<unsigned>(config_.port));
            closeSocket(sock_);
            sock_ = INVALID_SOCK;
            return false;
        }

        std::printf("[GrandCoopIV] Listening on UDP 0.0.0.0:%u (MaxPlayers=%u, Name='%s')\n",
                    static_cast<unsigned>(config_.port),
                    static_cast<unsigned>(config_.maxPlayers),
                    config_.serverName.c_str());
        if (!config_.hostUsername.empty()) {
            std::printf("[GrandCoopIV] Preferred HostUsername='%s'\n", config_.hostUsername.c_str());
        }
        std::printf("[GrandCoopIV] PreferLocalhostHost=%s AutoAssignFirstHost=%s AllowLiveHostSwap=%s DebugTelemetry=%s\n",
                    config_.preferLocalhostHost ? "true" : "false",
                    config_.autoAssignFirstHost ? "true" : "false",
                    config_.allowLiveHostSwap ? "true" : "false",
                    config_.debugTelemetry ? "true" : "false");

        exeDir_ = getExecutableDir();
        loadInitialPayload();
        lastPayloadCheckMs_ = nowMs();
        lastSyncDiffMs_ = lastPayloadCheckMs_;

        std::fflush(stdout);
        return true;
    }

    void run() {
        uint8_t buf[gciv::MAX_PACKET_BYTES + 64];

        while (g_running) {
            fd_set readSet;
            FD_ZERO(&readSet);
            FD_SET(sock_, &readSet);

            // sleep until the next timer is due (or a packet arrives), not a fixed 10ms spin
            uint64_t waitMs = msUntilNextTick(nowMs());
            timeval tv{};
            tv.tv_sec = static_cast<long>(waitMs / 1000);
            tv.tv_usec = static_cast<long>((waitMs % 1000) * 1000);

#ifdef _WIN32
            int ready = select(0, &readSet, nullptr, nullptr, &tv);
#else
            int ready = select(sock_ + 1, &readSet, nullptr, nullptr, &tv);
#endif
            if (ready > 0 && FD_ISSET(sock_, &readSet)) {
                for (;;) {
                    sockaddr_in from{};
                    socklen_t fromLen = sizeof(from);
                    int n = static_cast<int>(recvfrom(
                        sock_, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                        reinterpret_cast<sockaddr*>(&from), &fromLen));
                    if (n < 0) {
                        if (isWouldBlock() || isConnReset()) {
                            break;
                        }
                        break;
                    }
                    if (n > 0) {
                        handleDatagram(from, buf, static_cast<size_t>(n));
                    }
                }
            }

            tick(nowMs());
        }

        shutdown();
    }

    void shutdown() {
        if (sock_ != INVALID_SOCK) {
            for (auto& kv : clients_) {
                sendUnreliableRaw(kv.second.addr, gciv::MsgType::Disconnect, 0, 0, nullptr, 0);
            }
            clients_.clear();
            endpointToId_.clear();
            closeSocket(sock_);
            sock_ = INVALID_SOCK;
        }
#ifdef _WIN32
        if (wsaInitialized_) {
            WSACleanup();
            wsaInitialized_ = false;
        }
#endif
        std::printf("[GrandCoopIV] Server stopped cleanly.\n");
        std::fflush(stdout);
    }

private:
    ServerConfig config_;
    SocketHandle sock_ = INVALID_SOCK;
#ifdef _WIN32
    bool wsaInitialized_ = false;
#endif

    uint32_t nextPlayerId_ = 1;
    uint32_t hostPlayerId_ = 0;
    bool hostManuallySwapped_ = false;

    std::map<uint32_t, ClientSession> clients_;
    std::map<EndpointKey, uint32_t> endpointToId_;

    bool hasCachedWorldState_ = false;
    gciv::WorldStatePayload cachedWorldState_{};

    bool hasCachedCutscene_ = false;
    gciv::CutsceneEventPayload cachedCutscene_{};

    std::string exeDir_;
    std::string activePayloadPath_;
    FileStatInfo payloadStat_{};
    bool hasPayload_ = false;
    std::vector<uint8_t> payloadBytes_;
    uint64_t payloadHash_ = 0;
    uint32_t payloadTotalChunks_ = 0;
    uint64_t lastPayloadCheckMs_ = 0;
    uint64_t lastSyncDiffMs_ = 0;

    std::vector<std::string> buildPayloadCandidatePaths() const {
        std::vector<std::string> candidates;
        auto addUnique = [&](const std::string& p) {
            if (p.empty()) return;
            for (const auto& existing : candidates) {
                if (existing == p) return;
            }
            candidates.push_back(p);
        };

        addUnique(config_.clientPayloadPath);
        if (!exeDir_.empty() && !config_.clientPayloadPath.empty() &&
            !isAbsolutePath(config_.clientPayloadPath)) {
            addUnique(exeDir_ + "/" + config_.clientPayloadPath);
        }
        addUnique("GrandCoopIV.Client.dll");
        if (!exeDir_.empty()) {
            addUnique(exeDir_ + "/GrandCoopIV.Client.dll");
        }
        return candidates;
    }

    void loadInitialPayload() {
        auto candidates = buildPayloadCandidatePaths();
        for (const auto& path : candidates) {
            FileStatInfo st = statFile(path);
            if (!st.exists || st.size <= 1024) {
                continue;
            }
            std::vector<uint8_t> bytes;
            if (!readPayloadFileBytes(path, bytes)) {
                continue;
            }
            uint64_t hash = gciv::ComputeFnv1a64(bytes.data(), bytes.size());
            uint32_t totalBytes = static_cast<uint32_t>(bytes.size());
            uint32_t totalChunks = static_cast<uint32_t>(
                (static_cast<uint64_t>(totalBytes) + gciv::PAYLOAD_CHUNK_BYTES - 1u) /
                gciv::PAYLOAD_CHUNK_BYTES);

            activePayloadPath_ = path;
            payloadStat_ = st;
            payloadBytes_ = std::move(bytes);
            payloadHash_ = hash;
            payloadTotalChunks_ = totalChunks;
            hasPayload_ = true;

            std::printf("[GrandCoopIV] Loaded client payload '%s' (%u bytes, %u chunks, hash=0x%016" PRIx64 ")\n",
                        activePayloadPath_.c_str(),
                        static_cast<unsigned>(totalBytes),
                        static_cast<unsigned>(totalChunks),
                        payloadHash_);
            std::fflush(stdout);
            return;
        }

        hasPayload_ = false;
        std::printf("[GrandCoopIV] Warning: client payload not found ('%s'); hot-streaming disabled until file appears.\n",
                    config_.clientPayloadPath.c_str());
        std::fflush(stdout);
    }

    void checkPayloadUpdate() {
        std::string targetPath = activePayloadPath_;
        FileStatInfo st{};

        if (targetPath.empty()) {
            auto candidates = buildPayloadCandidatePaths();
            for (const auto& path : candidates) {
                FileStatInfo candSt = statFile(path);
                if (candSt.exists && candSt.size > 1024) {
                    targetPath = path;
                    st = candSt;
                    break;
                }
            }
            if (targetPath.empty()) {
                return;
            }
        } else {
            st = statFile(targetPath);
            if (!st.exists || st.size <= 1024) {
                return; // Ignore transient partial write / unlink during rebuild
            }
            if (hasPayload_ &&
                st.size == payloadStat_.size &&
                st.mtimeSec == payloadStat_.mtimeSec &&
                st.mtimeNsec == payloadStat_.mtimeNsec) {
                return;
            }
        }

        std::vector<uint8_t> newBytes;
        if (!readPayloadFileBytes(targetPath, newBytes)) {
            return; // Transient partial write or locked file; retry next interval
        }

        activePayloadPath_ = targetPath;
        payloadStat_ = st;

        uint64_t newHash = gciv::ComputeFnv1a64(newBytes.data(), newBytes.size());
        if (hasPayload_ && newHash == payloadHash_) {
            return;
        }

        uint32_t totalBytes = static_cast<uint32_t>(newBytes.size());
        uint32_t totalChunks = static_cast<uint32_t>(
            (static_cast<uint64_t>(totalBytes) + gciv::PAYLOAD_CHUNK_BYTES - 1u) /
            gciv::PAYLOAD_CHUNK_BYTES);

        payloadBytes_ = std::move(newBytes);
        payloadHash_ = newHash;
        payloadTotalChunks_ = totalChunks;
        hasPayload_ = true;

        std::printf("[GrandCoopIV] Hot-reloaded client payload (%u bytes, hash=0x%016" PRIx64 ") -> notifying %u connected client(s)\n",
                    static_cast<unsigned>(totalBytes),
                    payloadHash_,
                    static_cast<unsigned>(clients_.size()));
        std::fflush(stdout);

        gciv::ClientUpdateNotifyPayload notify{};
        notify.newPayloadHash = payloadHash_;
        notify.totalBytes = totalBytes;
        notify.totalChunks = totalChunks;

        for (auto& kv : clients_) {
            sendReliable(kv.second, gciv::MsgType::ClientUpdateNotify, 0, &notify, sizeof(notify));
        }
    }

    void sendRawBytes(const sockaddr_in& addr, const uint8_t* data, size_t len) {
        if (sock_ == INVALID_SOCK || len == 0 || len > static_cast<size_t>(gciv::MAX_PACKET_BYTES)) {
            return;
        }
        sendto(sock_, reinterpret_cast<const char*>(data), static_cast<int>(len), 0,
               reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    }

    void sendUnreliableRaw(const sockaddr_in& addr, gciv::MsgType type, uint32_t seq,
                           uint32_t senderId, const void* payload, size_t payloadLen) {
        if (sizeof(gciv::PacketHeader) + payloadLen > static_cast<size_t>(gciv::MAX_PACKET_BYTES)) {
            return;
        }
        uint8_t packet[gciv::MAX_PACKET_BYTES];
        gciv::PacketHeader hdr{};
        hdr.magic = gciv::PROTO_MAGIC;
        hdr.version = gciv::PROTO_VERSION;
        hdr.type = static_cast<uint8_t>(type);
        hdr.flags = gciv::FLAG_NONE;
        hdr.seq = seq;
        hdr.senderId = senderId;
        std::memcpy(packet, &hdr, sizeof(hdr));
        if (payload && payloadLen > 0) {
            std::memcpy(packet + sizeof(hdr), payload, payloadLen);
        }
        sendRawBytes(addr, packet, sizeof(hdr) + payloadLen);
    }

    void sendAck(const sockaddr_in& addr, uint32_t ackSeq) {
        gciv::AckPayload ack{};
        ack.ackSeq = ackSeq;
        sendUnreliableRaw(addr, gciv::MsgType::Ack, 0, 0, &ack, sizeof(ack));
    }

    void sendReliable(ClientSession& client, gciv::MsgType type, uint32_t senderId,
                      const void* payload, size_t payloadLen) {
        if (sizeof(gciv::PacketHeader) + payloadLen > static_cast<size_t>(gciv::MAX_PACKET_BYTES)) {
            return;
        }
        uint32_t seq = client.nextServerSeq++;
        std::vector<uint8_t> packet(sizeof(gciv::PacketHeader) + payloadLen);

        gciv::PacketHeader hdr{};
        hdr.magic = gciv::PROTO_MAGIC;
        hdr.version = gciv::PROTO_VERSION;
        hdr.type = static_cast<uint8_t>(type);
        hdr.flags = gciv::FLAG_RELIABLE;
        hdr.seq = seq;
        hdr.senderId = senderId;

        std::memcpy(packet.data(), &hdr, sizeof(hdr));
        if (payload && payloadLen > 0) {
            std::memcpy(packet.data() + sizeof(hdr), payload, payloadLen);
        }

        sendRawBytes(client.addr, packet.data(), packet.size());

        PendingReliable pending;
        pending.seq = seq;
        pending.bytes = std::move(packet);
        pending.lastSentMs = nowMs();
        pending.attempts = 1;
        client.pendingReliable.push_back(std::move(pending));
    }

    void sendUnreliable(ClientSession& client, gciv::MsgType type, uint32_t senderId,
                        const void* payload, size_t payloadLen) {
        sendUnreliableRaw(client.addr, type, client.nextServerSeq++, senderId, payload, payloadLen);
    }

    void sendToast(ClientSession& client, const std::string& text) {
        gciv::CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(gciv::CoopCmdKind::NotifyToast);
        cmd.targetPlayerId = client.id;
        copyFixedString(cmd.text, text);
        sendReliable(client, gciv::MsgType::CoopCmd, 0, &cmd, sizeof(cmd));
    }

    void clearCachedHostState() {
        hasCachedWorldState_ = false;
        std::memset(&cachedWorldState_, 0, sizeof(cachedWorldState_));
        hasCachedCutscene_ = false;
        std::memset(&cachedCutscene_, 0, sizeof(cachedCutscene_));
    }

    void broadcastRoleUpdate(uint32_t skipClientId = 0) {
        gciv::RoleUpdatePayload role{};
        role.hostPlayerId = hostPlayerId_;
        auto it = clients_.find(hostPlayerId_);
        if (it != clients_.end()) {
            copyFixedString(role.hostUsername, it->second.username);
        }
        for (auto& kv : clients_) {
            if (kv.first == skipClientId) continue;
            sendReliable(kv.second, gciv::MsgType::RoleUpdate, 0, &role, sizeof(role));
        }
    }

    void setHost(uint32_t newHostId, bool broadcastAll) {
        hostPlayerId_ = newHostId;
        clearCachedHostState();
        if (newHostId != 0) {
            auto it = clients_.find(newHostId);
            if (it != clients_.end()) {
                std::printf("[GrandCoopIV] Host changed -> '%s' (id=%u)\n",
                            it->second.username.c_str(), it->second.id);
                std::fflush(stdout);
            }
        }
        if (broadcastAll) {
            broadcastRoleUpdate();
        }
    }

    uint32_t selectNextHostId() const {
        if (clients_.empty()) return 0;

        if (!config_.hostUsername.empty()) {
            for (const auto& kv : clients_) {
                if (equalsIgnoreCase(kv.second.username, config_.hostUsername)) {
                    return kv.first;
                }
            }
        }

        if (config_.preferLocalhostHost) {
            for (const auto& kv : clients_) {
                if (isLocalhostIp(kv.second.endpoint.ip)) {
                    return kv.first;
                }
            }
        }

        return clients_.begin()->first;
    }

    void removeClient(uint32_t clientId, const char* reason) {
        auto it = clients_.find(clientId);
        if (it == clients_.end()) return;

        std::string username = it->second.username;
        EndpointKey ep = it->second.endpoint;
        bool wasHost = (clientId == hostPlayerId_);

        endpointToId_.erase(ep);
        clients_.erase(it);

        std::printf("[GrandCoopIV] Player left: '%s' (id=%u, %s:%u) [%s]\n",
                    username.c_str(), clientId, formatIp(ep.ip).c_str(),
                    static_cast<unsigned>(ep.port), reason);
        std::fflush(stdout);

        gciv::PlayerLeavePayload leave{};
        leave.playerId = clientId;
        for (auto& kv : clients_) {
            sendReliable(kv.second, gciv::MsgType::PlayerLeave, 0, &leave, sizeof(leave));
        }

        if (wasHost) {
            hostPlayerId_ = 0;
            hostManuallySwapped_ = false;
            clearCachedHostState();

            if (!clients_.empty()) {
                if (config_.autoAssignFirstHost) {
                    uint32_t nextHost = selectNextHostId();
                    setHost(nextHost, true);
                } else {
                    broadcastRoleUpdate();
                }
            }
        }
    }

    void handleDatagram(const sockaddr_in& from, const uint8_t* data, size_t len) {
        if (len < sizeof(gciv::PacketHeader) || len > static_cast<size_t>(gciv::MAX_PACKET_BYTES)) {
            return;
        }

        gciv::PacketHeader hdr{};
        std::memcpy(&hdr, data, sizeof(hdr));
        if (hdr.magic != gciv::PROTO_MAGIC || hdr.version != gciv::PROTO_VERSION) {
            return;
        }

        const uint8_t* payload = data + sizeof(gciv::PacketHeader);
        size_t payloadLen = len - sizeof(gciv::PacketHeader);
        auto msgType = static_cast<gciv::MsgType>(hdr.type);
        bool isReliable = (hdr.flags & gciv::FLAG_RELIABLE) != 0;

        EndpointKey ep{};
        ep.ip = ntohl(from.sin_addr.s_addr);
        ep.port = ntohs(from.sin_port);

        auto epIt = endpointToId_.find(ep);

        if (msgType == gciv::MsgType::ClientManifestReq) {
            if (isReliable) {
                sendAck(from, hdr.seq);
            }
            if (epIt != endpointToId_.end()) {
                auto cIt = clients_.find(epIt->second);
                if (cIt != clients_.end()) {
                    cIt->second.lastSeenMs = nowMs();
                }
            }
            handleClientManifestReq(from, payload, payloadLen);
            return;
        }

        if (msgType == gciv::MsgType::ClientChunkReq) {
            if (isReliable) {
                sendAck(from, hdr.seq);
            }
            if (epIt != endpointToId_.end()) {
                auto cIt = clients_.find(epIt->second);
                if (cIt != clients_.end()) {
                    cIt->second.lastSeenMs = nowMs();
                }
            }
            handleClientChunkReq(from, payload, payloadLen);
            return;
        }

        if (msgType == gciv::MsgType::Hello) {
            if (isReliable) {
                sendAck(from, hdr.seq);
            }
            if (epIt != endpointToId_.end()) {
                auto cIt = clients_.find(epIt->second);
                if (cIt != clients_.end()) {
                    if (isReliable && !cIt->second.recordReliableSeq(hdr.seq)) {
                        return; // Duplicate Hello retry
                    }
                    removeClient(cIt->first, "reconnected");
                }
            }
            handleHello(from, ep, hdr, isReliable, payload, payloadLen);
            return;
        }

        if (epIt == endpointToId_.end()) {
            return; // Unknown sender
        }

        auto cIt = clients_.find(epIt->second);
        if (cIt == clients_.end()) {
            endpointToId_.erase(epIt);
            return;
        }

        ClientSession& client = cIt->second;
        client.lastSeenMs = nowMs();

        if (msgType == gciv::MsgType::Ack) {
            if (payloadLen >= sizeof(gciv::AckPayload)) {
                gciv::AckPayload ack{};
                std::memcpy(&ack, payload, sizeof(ack));
                auto& queue = client.pendingReliable;
                queue.erase(
                    std::remove_if(queue.begin(), queue.end(),
                                   [&](const PendingReliable& p) { return p.seq == ack.ackSeq; }),
                    queue.end());
            }
            return;
        }

        if (isReliable) {
            sendAck(from, hdr.seq);
            if (!client.recordReliableSeq(hdr.seq)) {
                return; // Duplicate reliable packet
            }
        }

        switch (msgType) {
            case gciv::MsgType::Ping:
                handlePing(client, payload, payloadLen);
                break;
            case gciv::MsgType::Disconnect:
                removeClient(client.id, "client disconnect");
                break;
            case gciv::MsgType::HostSwapReq:
                handleHostSwapReq(client, payload, payloadLen);
                break;
            case gciv::MsgType::PlayerState:
                handlePlayerState(client, hdr.seq, payload, payloadLen);
                break;
            case gciv::MsgType::WorldState:
                handleWorldState(client, payload, payloadLen);
                break;
            case gciv::MsgType::MissionCamera:
                handleMissionCamera(client, hdr.seq, payload, payloadLen);
                break;
            case gciv::MsgType::VehicleBatch:
                handleVehicleBatch(client, payload, payloadLen);
                break;
            case gciv::MsgType::PedBatch:
                handlePedBatch(client, payload, payloadLen);
                break;
            case gciv::MsgType::BulletShot:
                handleBulletShot(client, payload, payloadLen);
                break;
            case gciv::MsgType::EntityDamage:
                handleEntityDamage(client, payload, payloadLen);
                break;
            case gciv::MsgType::PlayerHit:
                if (isReliable) handlePlayerHit(client, payload, payloadLen);
                break;
            case gciv::MsgType::CoopCmd:
                handleCoopCmd(client, payload, payloadLen);
                break;
            case gciv::MsgType::CutsceneEvent:
                handleCutsceneEvent(client, payload, payloadLen, hdr.seq);
                break;
            case gciv::MsgType::CharProfileReq:
                handleCharProfileReq(client);
                break;
            case gciv::MsgType::CharProfileSave:
                handleCharProfileSave(client, payload, payloadLen);
                break;
            case gciv::MsgType::TelemetryLog:
                handleTelemetryLog(client, payload, payloadLen);
                break;
            default:
                break;
        }
    }

    void handleHello(const sockaddr_in& from, const EndpointKey& ep,
                     const gciv::PacketHeader& hdr, bool isReliable,
                     const uint8_t* payload, size_t payloadLen) {
        if (payloadLen < sizeof(gciv::HelloPayload)) {
            return;
        }

        if (clients_.size() >= static_cast<size_t>(config_.maxPlayers)) {
            std::printf("[GrandCoopIV] Rejected %s:%u (server full)\n",
                        formatIp(ep.ip).c_str(), static_cast<unsigned>(ep.port));
            std::fflush(stdout);
            sendUnreliableRaw(from, gciv::MsgType::Disconnect, 0, 0, nullptr, 0);
            return;
        }

        gciv::HelloPayload hello{};
        std::memcpy(&hello, payload, sizeof(hello));

        uint32_t newId = nextPlayerId_++;
        std::string name = sanitizeDisplayText(readFixedString(hello.username));
        if (name.empty()) {
            name = "Player" + std::to_string(newId);
        }

        ClientSession session;
        session.id = newId;
        session.endpoint = ep;
        session.addr = from;
        session.username = name;
        session.episode = hello.episode;
        session.lastSeenMs = nowMs();
        if (isReliable) {
            session.recordReliableSeq(hdr.seq);
        }

        gciv::CharProfilePayload diskProfile{};
        if (loadProfileFromDisk(session.username, diskProfile)) {
            diskProfile.playerId = newId;
            session.activeProfile = diskProfile;
            session.hasActiveProfile = true;
        }
        session.hasLoadout = loadLoadoutFromDisk(session.username, session.loadout);

        clients_[newId] = std::move(session);
        endpointToId_[ep] = newId;
        ClientSession& newClient = clients_[newId];

        bool shouldBecomeHost = false;

        if (!config_.hostUsername.empty() && equalsIgnoreCase(newClient.username, config_.hostUsername)) {
            if (hostPlayerId_ != newId) {
                shouldBecomeHost = true;
            }
        } else if (hostPlayerId_ == 0) {
            if (config_.preferLocalhostHost && isLocalhostIp(ep.ip)) {
                shouldBecomeHost = true;
            } else if (config_.autoAssignFirstHost) {
                shouldBecomeHost = true;
            }
        } else if (!hostManuallySwapped_ && config_.hostUsername.empty() &&
                   config_.preferLocalhostHost && isLocalhostIp(ep.ip)) {
            auto hostIt = clients_.find(hostPlayerId_);
            if (hostIt != clients_.end() && !isLocalhostIp(hostIt->second.endpoint.ip)) {
                shouldBecomeHost = true;
            }
        }

        if (shouldBecomeHost) {
            setHost(newId, false);
        }

        std::printf("[GrandCoopIV] Player joined: '%s' (id=%u, role=%s, ep=%u, %s:%u)\n",
                    newClient.username.c_str(), newClient.id,
                    (newClient.id == hostPlayerId_) ? "HOST" : "PARTNER",
                    static_cast<unsigned>(newClient.episode),
                    formatIp(ep.ip).c_str(), static_cast<unsigned>(ep.port));
        std::fflush(stdout);

        // Send Welcome to new client
        gciv::WelcomePayload welcome{};
        welcome.playerId = newClient.id;
        welcome.hostPlayerId = hostPlayerId_;
        welcome.isHost = (newClient.id == hostPlayerId_) ? 1 : 0;
        welcome.maxPlayers = config_.maxPlayers;
        if (config_.friendlyFire) welcome.reserved |= gciv::SF_PLAYER_DAMAGE;
        copyFixedString(welcome.serverName, config_.serverName);
        sendReliable(newClient, gciv::MsgType::Welcome, 0, &welcome, sizeof(welcome));

        // Send existing roster to new client, and announce new client to existing peers
        gciv::PlayerJoinPayload joinNew{};
        joinNew.playerId = newClient.id;
        joinNew.isHost = (newClient.id == hostPlayerId_) ? 1 : 0;
        joinNew.episode = newClient.episode;
        copyFixedString(joinNew.username, newClient.username);

        for (auto& kv : clients_) {
            if (kv.first == newClient.id) continue;
            ClientSession& peer = kv.second;

            gciv::PlayerJoinPayload joinPeer{};
            joinPeer.playerId = peer.id;
            joinPeer.isHost = (peer.id == hostPlayerId_) ? 1 : 0;
            joinPeer.episode = peer.episode;
            copyFixedString(joinPeer.username, peer.username);
            sendReliable(newClient, gciv::MsgType::PlayerJoin, 0, &joinPeer, sizeof(joinPeer));

            sendReliable(peer, gciv::MsgType::PlayerJoin, 0, &joinNew, sizeof(joinNew));
        }

        if (shouldBecomeHost) {
            broadcastRoleUpdate(newClient.id);
        }

        // Replay cached Host world & cutscene state to late-joining Partners
        if (newClient.id != hostPlayerId_) {
            if (hasCachedWorldState_) {
                sendUnreliable(newClient, gciv::MsgType::WorldState, hostPlayerId_,
                               &cachedWorldState_, sizeof(cachedWorldState_));
            }
            if (hasCachedCutscene_) {
                sendReliable(newClient, gciv::MsgType::CutsceneEvent, hostPlayerId_,
                             &cachedCutscene_, sizeof(cachedCutscene_));
            }
        }
    }

    void handlePing(ClientSession& client, const uint8_t* payload, size_t payloadLen) {
        if (payloadLen < sizeof(gciv::PingPayload)) return;
        gciv::PingPayload ping{};
        std::memcpy(&ping, payload, sizeof(ping));
        sendUnreliable(client, gciv::MsgType::Pong, 0, &ping, sizeof(ping));
    }

    void handleHostSwapReq(ClientSession& client, const uint8_t* payload, size_t payloadLen) {
        if (payloadLen < sizeof(gciv::HostSwapReqPayload)) return;

        if (!config_.allowLiveHostSwap) {
            sendToast(client, "Live host swap is disabled on this server.");
            return;
        }

        gciv::HostSwapReqPayload req{};
        std::memcpy(&req, payload, sizeof(req));

        if (req.mode == 0) { // CLAIM
            if (hostPlayerId_ == client.id) {
                broadcastRoleUpdate();
                return;
            }
            hostManuallySwapped_ = true;
            setHost(client.id, true);
        } else if (req.mode == 1) { // PASS
            if (hostPlayerId_ != client.id) {
                sendToast(client, "Only the current Host can pass Host role.");
                return;
            }
            if (clients_.size() < 2) {
                sendToast(client, "No other player connected to pass Host to.");
                return;
            }
            uint32_t nextHost = 0;
            auto it = clients_.upper_bound(client.id);
            if (it != clients_.end()) {
                nextHost = it->first;
            } else {
                for (const auto& kv : clients_) {
                    if (kv.first != client.id) {
                        nextHost = kv.first;
                        break;
                    }
                }
            }
            if (nextHost != 0) {
                hostManuallySwapped_ = true;
                setHost(nextHost, true);
            }
        }
    }

    void handlePlayerState(ClientSession& client, uint32_t seq,
                           const uint8_t* payload, size_t payloadLen) {
        if (payloadLen < sizeof(gciv::PlayerStatePayload)) return;
        gciv::PlayerStatePayload st{};
        std::memcpy(&st, payload, sizeof(st));
        if (!client.playerStateSequence.Accept(seq)) return;
        st.playerId = client.id;
        client.playerState = st;
        client.playerStateMs = nowMs();

        for (auto& kv : clients_) {
            if (kv.first == client.id) continue;
            sendUnreliable(kv.second, gciv::MsgType::PlayerState, client.id, &st, sizeof(st));
        }
    }

    void handleMissionCamera(ClientSession& client, uint32_t seq,
                             const uint8_t* payload, size_t payloadLen) {
        if (client.id != hostPlayerId_ || payloadLen != sizeof(gciv::MissionCameraPayload)) return;
        gciv::MissionCameraPayload pose{};
        std::memcpy(&pose, payload, sizeof(pose));
        if (!gciv::policy::ScriptedCameraPolicy::IsValid(pose) ||
            !client.missionCameraSequence.Accept(seq)) return;
        // The receiving game compares against its live episode. The episode in Hello
        // can be stale when a player switches episodes without reconnecting.
        for (auto& kv : clients_) {
            if (kv.first != client.id) {
                sendUnreliable(kv.second, gciv::MsgType::MissionCamera, client.id, &pose, sizeof(pose));
            }
        }
    }

    void handleWorldState(ClientSession& client, const uint8_t* payload, size_t payloadLen) {
        if (client.id != hostPlayerId_) return;
        if (payloadLen < sizeof(gciv::WorldStatePayload)) return;

        gciv::WorldStatePayload ws{};
        std::memcpy(&ws, payload, sizeof(ws));
        if (ws.blipCount > gciv::MAX_SYNCED_BLIPS) {
            ws.blipCount = static_cast<uint8_t>(gciv::MAX_SYNCED_BLIPS);
        }
        ws.missionHint[sizeof(ws.missionHint) - 1] = '\0';

        cachedWorldState_ = ws;
        hasCachedWorldState_ = true;

        for (auto& kv : clients_) {
            if (kv.first == hostPlayerId_) continue;
            sendUnreliable(kv.second, gciv::MsgType::WorldState, client.id, &ws, sizeof(ws));
        }
    }

    void handleVehicleBatch(ClientSession& client, const uint8_t* payload, size_t payloadLen) {
        if (payloadLen < sizeof(gciv::VehicleBatchPayload)) return;

        gciv::VehicleBatchPayload batch{};
        std::memcpy(&batch, payload, sizeof(batch));
        if (batch.count > gciv::MAX_VEHICLES_PER_BATCH) return;

        if (client.id == hostPlayerId_) {
            for (auto& kv : clients_) {
                if (kv.first == hostPlayerId_) continue;
                sendUnreliable(kv.second, gciv::MsgType::VehicleBatch, client.id,
                               &batch, sizeof(batch));
            }
            return;
        }

        // Partner-owned vehicle sync (e.g. Partner driving a Wingman ride)
        if (batch.isFullSnapshot != 0 || batch.count == 0) {
            return;
        }

        gciv::VehicleBatchPayload filtered{};
        filtered.timestampMs = batch.timestampMs;
        filtered.isFullSnapshot = 0;
        filtered.count = 0;

        for (uint8_t i = 0; i < batch.count; ++i) {
            if (batch.vehicles[i].ownerPlayerId == client.id &&
                filtered.count < gciv::MAX_VEHICLES_PER_BATCH) {
                filtered.vehicles[filtered.count++] = batch.vehicles[i];
            }
        }

        if (filtered.count == 0) {
            return;
        }

        for (auto& kv : clients_) {
            if (kv.first == client.id) continue;
            sendUnreliable(kv.second, gciv::MsgType::VehicleBatch, client.id,
                           &filtered, sizeof(filtered));
        }
    }

    void handlePedBatch(ClientSession& client, const uint8_t* payload, size_t payloadLen) {
        if (client.id != hostPlayerId_) return;
        if (payloadLen < sizeof(gciv::PedBatchPayload)) return;

        gciv::PedBatchPayload batch{};
        std::memcpy(&batch, payload, sizeof(batch));
        if (batch.count > gciv::MAX_PEDS_PER_BATCH) return;

        for (auto& kv : clients_) {
            if (kv.first == hostPlayerId_) continue;
            sendUnreliable(kv.second, gciv::MsgType::PedBatch, client.id, &batch, sizeof(batch));
        }
    }

    void handleBulletShot(ClientSession& client, const uint8_t* payload, size_t payloadLen) {
        if (payloadLen < sizeof(gciv::BulletShotPayload)) return;
        gciv::BulletShotPayload shot{};
        std::memcpy(&shot, payload, sizeof(shot));
        shot.shooterPlayerId = client.id;

        for (auto& kv : clients_) {
            if (kv.first == client.id) continue;
            sendReliable(kv.second, gciv::MsgType::BulletShot, client.id, &shot, sizeof(shot));
        }
    }

    void handlePlayerHit(const ClientSession& client, const uint8_t* payload, size_t payloadLen) {
        if (payloadLen != sizeof(gciv::PlayerHitPayload)) return;
        gciv::PlayerHitPayload hit{};
        std::memcpy(&hit, payload, sizeof(hit));
        const auto target = clients_.find(hit.targetPlayerId);
        if (target == clients_.end() ||
            !gciv::policy::PlayerDamagePolicy::CanRelay(
                config_.friendlyFire, client.playerState, target->second.playerState, hit)) return;
        sendReliable(target->second, gciv::MsgType::PlayerHit, client.id, &hit, sizeof(hit));
    }

    void handleEntityDamage(ClientSession& client, const uint8_t* payload, size_t payloadLen) {
        if (payloadLen < sizeof(gciv::EntityDamagePayload)) return;
        if (!hostPlayerId_) return;
        gciv::EntityDamagePayload dmg{};
        std::memcpy(&dmg, payload, sizeof(dmg));
        dmg.attackerPlayerId = client.id;

        if (client.id != hostPlayerId_) {
            auto host = clients_.find(hostPlayerId_);
            if (host != clients_.end())
                sendReliable(host->second, gciv::MsgType::EntityDamage, client.id, &dmg, sizeof(dmg));
            return;
        }
        if (!config_.friendlyFire || dmg.isVehicle != 1 || dmg.damage <= 0 || dmg.damage > 1000) return;
        ClientSession* driver = nullptr;
        const auto now = nowMs();
        for (auto& pair : clients_) {
            auto& peer = pair.second;
            if (!gciv::policy::PlayerDamagePolicy::DrivesTarget(
                    peer.playerState, now - peer.playerStateMs, dmg.targetNetId)) continue;
            if (driver || peer.id == client.id) return; // ambiguous during seat changes
            driver = &peer;
        }
        if (driver) sendReliable(*driver, gciv::MsgType::EntityDamage, client.id, &dmg, sizeof(dmg));
    }

    void handleCutsceneEvent(ClientSession& client, const uint8_t* payload, size_t payloadLen,
                             uint32_t seq) {
        if (client.id != hostPlayerId_) return;
        if (payloadLen < sizeof(gciv::CutsceneEventPayload)) return;

        gciv::CutsceneEventPayload ev{};
        std::memcpy(&ev, payload, sizeof(ev));
        ev.cutsceneName[sizeof(ev.cutsceneName) - 1] = '\0';

        if (ev.active != 0 && !gciv::policy::CutsceneNamePolicy::IsValidCutsceneName(ev.cutsceneName)) {
            return;
        }
        if (!client.cutsceneEventSequence.Accept(seq)) return;

        if (ev.active != 0) {
            cachedCutscene_ = ev;
            hasCachedCutscene_ = true;
        } else {
            hasCachedCutscene_ = false;
        }

        for (auto& kv : clients_) {
            if (kv.first == hostPlayerId_) continue;
            sendReliable(kv.second, gciv::MsgType::CutsceneEvent, client.id, &ev, sizeof(ev));
        }
    }

    void handleCoopCmd(ClientSession& client, const uint8_t* payload, size_t payloadLen) {
        if (payloadLen < sizeof(gciv::CoopCmdPayload)) return;
        gciv::CoopCmdPayload cmd{};
        std::memcpy(&cmd, payload, sizeof(cmd));
        cmd.text[sizeof(cmd.text) - 1] = '\0';

        auto kind = static_cast<gciv::CoopCmdKind>(cmd.kind);
        switch (kind) {
            case gciv::CoopCmdKind::SpawnWingmanReq: {
                if (hostPlayerId_ == 0 || hostPlayerId_ == client.id) break;
                auto hostIt = clients_.find(hostPlayerId_);
                if (hostIt != clients_.end()) {
                    cmd.targetPlayerId = client.id;
                    sendReliable(hostIt->second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                }
                break;
            }
            case gciv::CoopCmdKind::WingmanReady: {
                if (client.id != hostPlayerId_) break;
                if (cmd.targetPlayerId != 0) {
                    auto targetIt = clients_.find(cmd.targetPlayerId);
                    if (targetIt != clients_.end()) {
                        sendReliable(targetIt->second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                    }
                } else {
                    for (auto& kv : clients_) {
                        if (kv.first == client.id) continue;
                        sendReliable(kv.second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                    }
                }
                break;
            }
            case gciv::CoopCmdKind::SummonAll: {
                if (cmd.targetPlayerId == 0) {
                    cmd.targetPlayerId = client.id;
                }
                for (auto& kv : clients_) {
                    if (kv.first == client.id) continue;
                    sendReliable(kv.second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                }
                break;
            }
            case gciv::CoopCmdKind::HostSwitchRegroup: {
                if (client.id != hostPlayerId_) break;
                for (auto& kv : clients_) {
                    if (kv.first == hostPlayerId_) continue;
                    sendReliable(kv.second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                }
                break;
            }
            case gciv::CoopCmdKind::SwapSeatsReq: {
                if (cmd.targetPlayerId != 0 && cmd.targetPlayerId != client.id) {
                    auto targetIt = clients_.find(cmd.targetPlayerId);
                    if (targetIt != clients_.end()) {
                        sendReliable(targetIt->second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                    }
                } else if (hostPlayerId_ != 0 && client.id != hostPlayerId_) {
                    auto hostIt = clients_.find(hostPlayerId_);
                    if (hostIt != clients_.end()) {
                        cmd.targetPlayerId = client.id;
                        sendReliable(hostIt->second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                    }
                } else {
                    for (auto& kv : clients_) {
                        if (kv.first == client.id) continue;
                        sendReliable(kv.second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                    }
                }
                break;
            }
            case gciv::CoopCmdKind::NotifyToast: {
                if (handleLoadoutMsg(client, cmd.text)) break; // addressed to the server: never relayed
                if (cmd.targetPlayerId != 0) {
                    auto targetIt = clients_.find(cmd.targetPlayerId);
                    if (targetIt != clients_.end()) {
                        sendReliable(targetIt->second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                    }
                } else {
                    for (auto& kv : clients_) {
                        if (kv.first == client.id) continue;
                        sendReliable(kv.second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                    }
                }
                break;
            }
            case gciv::CoopCmdKind::ExplosionSync:
            case gciv::CoopCmdKind::ClearWanted:
            case gciv::CoopCmdKind::RadioSync: {
                if (cmd.targetPlayerId != 0 && cmd.targetPlayerId != client.id) {
                    auto targetIt = clients_.find(cmd.targetPlayerId);
                    if (targetIt != clients_.end()) {
                        sendReliable(targetIt->second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                    }
                    break;
                }
                for (auto& kv : clients_) {
                    if (kv.first == client.id) continue;
                    sendReliable(kv.second, gciv::MsgType::CoopCmd, client.id, &cmd, sizeof(cmd));
                }
                break;
            }
            case gciv::CoopCmdKind::BugReport: {
                std::string note = sanitizeDisplayText(readFixedString(cmd.text));
                std::printf("[GrandCoopIV] [BUG REPORT] '%s' (id=%u, role=%s) pos=(%.1f,%.1f,%.1f) vis=%u/%u %s\n",
                            client.username.c_str(),
                            client.id,
                            (client.id == hostPlayerId_) ? "HOST" : "PARTNER",
                            cmd.x, cmd.y, cmd.z,
                            static_cast<unsigned>(cmd.flag),
                            static_cast<unsigned>(cmd.netId),
                            note.c_str());
                std::fflush(stdout);
                break;
            }
            case gciv::CoopCmdKind::SyncTelemetry: {
                std::string txt = readFixedString(cmd.text);
                auto& t = client.telem;
                t.valid = true;
                t.recvMs = nowMs();
                t.x = cmd.x;
                t.y = cmd.y;
                t.z = cmd.z;
                t.vehNet = cmd.netId;
                t.seat = cmd.seatIndex;
                t.visRemotes = static_cast<uint32_t>(cmd.flag);
                t.totalRemotes = cmd.targetPlayerId;
                std::sscanf(txt.c_str(),
                            "ep=%d hp=%u w=%u t=%u:%u we=%u m=%d c=%d p=%u v=%u sv=%u sp=%u",
                            &t.ep, &t.hp, &t.wanted, &t.hr, &t.mn, &t.weather,
                            &t.mission, &t.cutscene, &t.pedPool, &t.vehPool, &t.syncVehs, &t.syncPeds);
                break;
            }
            default:
                break;
        }
    }

    // "@SYS:LDO:" = the client reports its weapons; saved next to its outfit in profiles/<user>.ini.
    bool handleLoadoutMsg(ClientSession& client, const char* text) {
        gciv::policy::Loadout done;
        bool complete = false;
        if (!gciv::policy::ConsumeClientLoadoutMsg(text, client.loadoutAsm, done, complete)) return false;
        if (complete) {
            client.loadout = done;
            client.hasLoadout = true;
            saveProfileToDisk(client.username, client.hasActiveProfile ? &client.activeProfile : nullptr, &client.loadout);
            std::printf("[GrandCoopIV] Saved %u weapons for %s\n", static_cast<unsigned>(done.Count()),
                        client.username.c_str());
        }
        return true;
    }

    // "@SYS:LDS:" = tell the client what is saved for it (an empty set when nothing is).
    void sendSavedLoadout(ClientSession& client) {
        char body[gciv::policy::LoadoutCodec::kMaxMsgs][gciv::policy::LoadoutCodec::kBodyMax]{};
        const size_t n = gciv::policy::LoadoutCodec::Encode("LDS", ++client.loadoutSet, client.loadout, body);
        for (size_t i = 0; i < n; ++i) {
            gciv::CoopCmdPayload cmd{};
            cmd.kind = static_cast<uint8_t>(gciv::CoopCmdKind::NotifyToast);
            std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:%.56s", body[i]);
            sendReliable(client, gciv::MsgType::CoopCmd, 0, &cmd, sizeof(cmd));
        }
    }

    void handleCharProfileSave(ClientSession& client, const uint8_t* payload, size_t payloadLen) {
        if (payloadLen < sizeof(gciv::CharProfilePayload)) return;

        gciv::CharProfilePayload prof{};
        std::memcpy(&prof, payload, sizeof(prof));
        prof.enabled = prof.enabled ? 1 : 0;
        prof.gender = prof.gender ? 1 : 0;
        prof.playerId = client.id;

        client.activeProfile = prof;
        client.hasActiveProfile = true;

        saveProfileToDisk(client.username, &prof, client.hasLoadout ? &client.loadout : nullptr);

        for (auto& kv : clients_) {
            if (kv.first == client.id) continue;
            sendReliable(kv.second, gciv::MsgType::CharProfileData, client.id, &prof, sizeof(prof));
        }
    }

    void handleCharProfileReq(ClientSession& client) {
        sendSavedLoadout(client);
        if (!client.hasActiveProfile) {
            gciv::CharProfilePayload loaded{};
            if (loadProfileFromDisk(client.username, loaded)) {
                loaded.playerId = client.id;
                client.activeProfile = loaded;
                client.hasActiveProfile = true;
            }
        }

        // Send own saved profile (playerId = 0 for self-load)
        gciv::CharProfilePayload selfProfile =
            client.hasActiveProfile ? client.activeProfile : makeDefaultProfile();
        selfProfile.playerId = 0;
        sendReliable(client, gciv::MsgType::CharProfileData, 0, &selfProfile, sizeof(selfProfile));

        // Send all other connected peers' active profiles, and broadcast this client's
        // newly loaded profile to already-connected peers so join order never hides outfits.
        for (auto& kv : clients_) {
            if (kv.first == client.id) continue;
            if (kv.second.hasActiveProfile) {
                gciv::CharProfilePayload peerProfile = kv.second.activeProfile;
                peerProfile.playerId = kv.first;
                sendReliable(client, gciv::MsgType::CharProfileData, kv.first,
                             &peerProfile, sizeof(peerProfile));
            }
            if (client.hasActiveProfile) {
                gciv::CharProfilePayload ownForPeer = client.activeProfile;
                ownForPeer.playerId = client.id;
                sendReliable(kv.second, gciv::MsgType::CharProfileData, client.id,
                             &ownForPeer, sizeof(ownForPeer));
            }
        }
    }

    void handleTelemetryLog(ClientSession& client, const uint8_t* payload, size_t payloadLen) {
        if (!config_.debugTelemetry) return;
        if (payloadLen == 0) return;

        size_t copyLen = std::min(payloadLen, sizeof(gciv::TelemetryLogPayload::message) - 1);
        char buf[sizeof(gciv::TelemetryLogPayload::message)];
        std::memcpy(buf, payload, copyLen);
        buf[copyLen] = '\0';

        std::string msg = sanitizeDisplayText(std::string(buf));
        const char* role = (client.id == hostPlayerId_) ? "HOST" : "PARTNER";
        std::printf("[TELEM:%s:%s] %s\n", role, client.username.c_str(), msg.c_str());
        std::fflush(stdout);
    }

    void handleClientManifestReq(const sockaddr_in& from, const uint8_t* payload, size_t payloadLen) {
        (void)payload;
        (void)payloadLen;

        gciv::ClientManifestRespPayload resp{};
        if (hasPayload_ && !payloadBytes_.empty()) {
            resp.payloadHash = payloadHash_;
            resp.totalBytes = static_cast<uint32_t>(payloadBytes_.size());
            resp.totalChunks = payloadTotalChunks_;
            resp.chunkSize = gciv::PAYLOAD_CHUNK_BYTES;
            resp.hasPayload = 1;
        } else {
            resp.payloadHash = 0;
            resp.totalBytes = 0;
            resp.totalChunks = 0;
            resp.chunkSize = gciv::PAYLOAD_CHUNK_BYTES;
            resp.hasPayload = 0;
        }
        copyFixedString(resp.serverName, config_.serverName);
        sendUnreliableRaw(from, gciv::MsgType::ClientManifestResp, 0, 0, &resp, sizeof(resp));
    }

    void handleClientChunkReq(const sockaddr_in& from, const uint8_t* payload, size_t payloadLen) {
        if (!hasPayload_ || payloadBytes_.empty()) {
            return;
        }
        if (payloadLen < sizeof(gciv::ClientChunkReqPayload)) {
            return;
        }

        gciv::ClientChunkReqPayload req{};
        std::memcpy(&req, payload, sizeof(req));

        if (req.payloadHash != payloadHash_ || req.startChunk >= payloadTotalChunks_) {
            return;
        }

        uint16_t count = req.count;
        if (count < 1) {
            count = 1;
        } else if (count > PAYLOAD_MAX_BURST) {
            count = PAYLOAD_MAX_BURST;
        }

        for (uint16_t i = 0; i < count; ++i) {
            uint32_t chunkIdx = req.startChunk + static_cast<uint32_t>(i);
            if (chunkIdx >= payloadTotalChunks_) {
                break;
            }
            size_t offset = static_cast<size_t>(chunkIdx) * gciv::PAYLOAD_CHUNK_BYTES;
            if (offset >= payloadBytes_.size()) {
                break;
            }
            size_t remaining = payloadBytes_.size() - offset;
            uint16_t dataLen = static_cast<uint16_t>(
                std::min<size_t>(remaining, gciv::PAYLOAD_CHUNK_BYTES));

            gciv::ClientChunkDataPayload chunk{};
            chunk.payloadHash = payloadHash_;
            chunk.chunkIndex = chunkIdx;
            chunk.dataLen = dataLen;
            chunk.reserved = 0;
            std::memcpy(chunk.data, payloadBytes_.data() + offset, dataLen);

            sendUnreliableRaw(from, gciv::MsgType::ClientChunkData, chunkIdx, 0,
                              &chunk, sizeof(chunk));
        }
    }

    // time until tick() has something to do: payload file check, a heartbeat timeout or a reliable resend
    uint64_t msUntilNextTick(uint64_t now) const {
        uint64_t due = lastPayloadCheckMs_ + PAYLOAD_WATCH_INTERVAL_MS;
        if (clients_.size() >= 2) {
            due = std::min(due, lastSyncDiffMs_ + SYNC_DIFF_INTERVAL_MS);
        }
        for (const auto& kv : clients_) {
            const ClientSession& client = kv.second;
            due = std::min(due, client.lastSeenMs + HEARTBEAT_TIMEOUT_MS);
            for (const auto& p : client.pendingReliable) {
                due = std::min(due, p.lastSentMs + RELIABLE_RETRY_MS);
            }
        }
        return due > now ? due - now : 0;
    }

    void tickSyncDiff(uint64_t now) {
        if (clients_.size() < 2 || hostPlayerId_ == 0) return;
        auto hostIt = clients_.find(hostPlayerId_);
        if (hostIt == clients_.end()) return;
        const auto& h = hostIt->second.telem;
        if (!h.valid || (now - h.recvMs) > 15000) return;

        for (auto& kv : clients_) {
            if (kv.first == hostPlayerId_) continue;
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

    void tick(uint64_t now) {
        if (now - lastPayloadCheckMs_ >= PAYLOAD_WATCH_INTERVAL_MS) {
            lastPayloadCheckMs_ = now;
            checkPayloadUpdate();
        }
        if (now - lastSyncDiffMs_ >= SYNC_DIFF_INTERVAL_MS) {
            lastSyncDiffMs_ = now;
            tickSyncDiff(now);
        }

        std::vector<uint32_t> timedOut;

        for (auto& kv : clients_) {
            ClientSession& client = kv.second;

            if (now - client.lastSeenMs >= HEARTBEAT_TIMEOUT_MS) {
                timedOut.push_back(kv.first);
                continue;
            }

            auto& queue = client.pendingReliable;
            for (auto it = queue.begin(); it != queue.end();) {
                if (now - it->lastSentMs >= RELIABLE_RETRY_MS) {
                    if (it->attempts >= RELIABLE_MAX_ATTEMPTS) {
                        it = queue.erase(it);
                        continue;
                    }
                    sendRawBytes(client.addr, it->bytes.data(), it->bytes.size());
                    it->lastSentMs = now;
                    it->attempts++;
                }
                ++it;
            }
        }

        for (uint32_t id : timedOut) {
            auto it = clients_.find(id);
            if (it != clients_.end()) {
                sendUnreliableRaw(it->second.addr, gciv::MsgType::Disconnect, 0, 0, nullptr, 0);
                removeClient(id, "heartbeat timeout");
            }
        }
    }
};

} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    std::string configPath = "GrandCoopIV.Server.ini";
    uint16_t portOverride = 0;
    bool debugOverride = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--config" && i + 1 < argc) {
            configPath = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            long p = std::strtol(argv[++i], nullptr, 10);
            if (p >= 1 && p <= 65535) {
                portOverride = static_cast<uint16_t>(p);
            }
        } else if (arg == "--debug-telemetry") {
            debugOverride = true;
        }
    }

    ServerConfig cfg = loadOrCreateConfig(configPath);
    if (portOverride != 0) {
        cfg.port = portOverride;
    }
    if (debugOverride) {
        cfg.debugTelemetry = true;
    }

    CoopServer server(cfg);
    if (!server.start()) {
        return 1;
    }
    server.run();
    return 0;
}
