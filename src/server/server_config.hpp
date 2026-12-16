#pragma once

#include "shared/loadout_codec.hpp"
#include "shared/protocol.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

// Server startup settings, paths and persisted player profiles.
namespace {

inline void makeDir(const char* path) {
#ifdef _WIN32
    _mkdir(path);
#else
    mkdir(path, 0755);
#endif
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

} // namespace
