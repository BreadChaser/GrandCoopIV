#pragma once

#include "iv_hooks.hpp"
#include "../shared/protocol.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

namespace gciv {

struct ClientConfig {
    std::string serverIp       = "127.0.0.1";
    uint16_t    serverPort     = DEFAULT_PORT;
    std::string username       = "Player";
    bool        autoConnect    = false;
    bool        cleanWorld     = true;
    bool        cutsceneSync   = true;
    bool        partnerHud     = true;
    bool        autoFollowHost = true;
    bool        debugTelemetry = false;

    std::string GetIniPath() const {
        return Logger::Instance().GetAsiDir() + "GrandCoopIV.ini";
    }

    static std::string Trim(const std::string& s) {
        size_t a = 0;
        while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
        size_t b = s.size();
        while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
        return s.substr(a, b - a);
    }

    static bool ParseBool(const std::string& v, bool fallback) {
        std::string low = v;
        std::transform(low.begin(), low.end(), low.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (low == "1" || low == "true" || low == "yes" || low == "on")  return true;
        if (low == "0" || low == "false" || low == "no" || low == "off") return false;
        return fallback;
    }

    static std::string SanitizeUsername(const std::string& raw) {
        std::string out;
        out.reserve(31);
        for (char c : raw) {
            if (out.size() >= 24) break;
            unsigned char uc = static_cast<unsigned char>(c);
            if (uc >= 0x20 && uc <= 0x7E) {
                out.push_back(c);
            }
        }
        out = Trim(out);
        return out.empty() ? "Player" : out;
    }

    void Load() {
        std::string path = GetIniPath();
        std::ifstream in(path);
        if (!in.is_open()) {
            GCIV_LOG("Config not found at %s, creating default GrandCoopIV.ini", path.c_str());
            Save();
            return;
        }

        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::string trimmed = Trim(line);
            if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';' || trimmed[0] == '[')
                continue;
            size_t eq = trimmed.find('=');
            if (eq == std::string::npos) continue;

            std::string key = Trim(trimmed.substr(0, eq));
            std::string val = Trim(trimmed.substr(eq + 1));

            if (key == "ServerIP" && !val.empty()) {
                serverIp = val.substr(0, 63);
            } else if (key == "ServerPort") {
                int p = std::atoi(val.c_str());
                if (p >= 1 && p <= 65535) serverPort = static_cast<uint16_t>(p);
            } else if (key == "Username") {
                username = SanitizeUsername(val);
            } else if (key == "AutoConnect") {
                autoConnect = ParseBool(val, autoConnect);
            } else if (key == "CleanWorld") {
                cleanWorld = ParseBool(val, cleanWorld);
            } else if (key == "CutsceneSync") {
                cutsceneSync = ParseBool(val, cutsceneSync);
            } else if (key == "PartnerHud") {
                partnerHud = ParseBool(val, partnerHud);
            } else if (key == "AutoFollowHost") {
                autoFollowHost = ParseBool(val, autoFollowHost);
            } else if (key == "DebugTelemetry") {
                debugTelemetry = ParseBool(val, debugTelemetry);
            }
        }
        GCIV_LOG("Config loaded: %s:%u user='%s' autoConnect=%d cleanWorld=%d cutsceneSync=%d",
                 serverIp.c_str(), serverPort, username.c_str(),
                 autoConnect ? 1 : 0, cleanWorld ? 1 : 0, cutsceneSync ? 1 : 0);
    }

    void Save() const {
        std::string path = GetIniPath();
        std::ofstream out(path, std::ios::trunc);
        if (!out.is_open()) {
            GCIV_LOG("WARN: Failed to write config to %s", path.c_str());
            return;
        }
        out << "[GrandCoopIV]\n"
            << "ServerIP=" << serverIp << "\n"
            << "ServerPort=" << serverPort << "\n"
            << "Username=" << username << "\n"
            << "AutoConnect=" << (autoConnect ? "true" : "false") << "\n"
            << "CleanWorld=" << (cleanWorld ? "true" : "false") << "\n"
            << "CutsceneSync=" << (cutsceneSync ? "true" : "false") << "\n"
            << "PartnerHud=" << (partnerHud ? "true" : "false") << "\n"
            << "AutoFollowHost=" << (autoFollowHost ? "true" : "false") << "\n"
            << "DebugTelemetry=" << (debugTelemetry ? "true" : "false") << "\n";
    }
};

} // namespace gciv
