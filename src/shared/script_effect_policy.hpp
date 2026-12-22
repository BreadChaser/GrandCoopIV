#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace gciv::policy {

// Fire, smoke and sparks a mission script puts somewhere in the world.
// "FX+:id:scale:rx:ry:rz:name" (id 0: a single burst; hundredths, degrees; the place travels with the command) and "FX-:id".
struct ScriptEffect {
    static constexpr float kRangeM = 200.0f;
    static constexpr size_t kMaxName = 29;

    uint32_t id = 0;
    float scale = 1.0f, rx = 0, ry = 0, rz = 0;
    std::string name;

    static bool ValidName(const std::string& n) {
        if (n.empty() || n.size() > kMaxName) return false;
        for (char c : n) {
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
        }
        return true;
    }

    std::string Encode() const {
        char out[64];
        const auto deg = [](float v) { return std::isfinite(v) ? static_cast<int>(std::lround(std::fmod(v, 360.0f))) : 0; };
        std::snprintf(out, sizeof(out), "FX+:%X:%d:%d:%d:%d:%s", static_cast<unsigned>(id), static_cast<int>(std::lround(scale * 100.0f)),
                      deg(rx), deg(ry), deg(rz), name.c_str());
        return out;
    }

    static bool Decode(const char* text, ScriptEffect& out) {
        unsigned id = 0;
        int scale = 0, rx = 0, ry = 0, rz = 0;
        char name[40] = {};
        if (std::sscanf(text, "FX+:%X:%d:%d:%d:%d:%39s", &id, &scale, &rx, &ry, &rz, name) != 6) return false;
        if (scale <= 0 || scale > 2000 || !ValidName(name)) return false;
        out = {id, static_cast<float>(scale) / 100.0f, static_cast<float>(rx), static_cast<float>(ry), static_cast<float>(rz), name};
        return true;
    }
};

} // namespace gciv::policy
