#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace gciv::policy {

// Where and how deep the real car is dented: "@SYS:VDT:net:levels", one digit per measured spot. The copy
// is dented in the same spots; its own bumps never dent it.
struct VehicleDents {
    static constexpr int kSpots = 10;
    static constexpr float kLevelM = 0.05f;        // depth of one level
    static constexpr float kDamagePerLevel = 50.f; // measured: DAMAGE_CAR by 50 dents 0.047 m
    static constexpr int kMaxLevel = 9;
    using Levels = std::array<uint8_t, kSpots>;

    struct Spot { float x, y, z; }; // from the centre of the vehicle; half width, length and height = 1

    static Spot At(int i) {
        static constexpr Spot spots[kSpots] = {{-0.75f, 0.95f, 0}, {0, 0.98f, 0}, {0.75f, 0.95f, 0}, {-0.75f, -0.95f, 0}, {0, -0.98f, 0},
                                               {0.75f, -0.95f, 0}, {-0.95f, 0.3f, 0}, {0.95f, 0.3f, 0}, {-0.95f, -0.4f, 0}, {0.95f, -0.4f, 0}};
        return spots[i];
    }

    static uint8_t Level(float depth) {
        if (!std::isfinite(depth) || depth <= 0) return 0;
        return static_cast<uint8_t>(std::min<long>(std::lround(depth / kLevelM), kMaxLevel));
    }

    // Damage for the spot; 0: deep enough. One level is within what a dent next to it brings along.
    static float Missing(uint8_t real, uint8_t copy) {
        return real > copy && (real - copy > 1 || copy == 0) ? static_cast<float>(real - copy) * kDamagePerLevel : 0.0f;
    }

    static std::string Encode(uint32_t netId, const Levels& levels) {
        char out[40];
        int at = std::snprintf(out, sizeof(out), "VDT:%X:", static_cast<unsigned>(netId));
        for (uint8_t l : levels) out[at++] = static_cast<char>('0' + std::min<int>(l, kMaxLevel));
        out[at] = '\0';
        return out;
    }

    static bool Decode(const char* text, uint32_t& netId, Levels& levels) {
        unsigned net = 0;
        char digits[16] = {};
        if (std::sscanf(text, "VDT:%X:%15[0-9]", &net, digits) != 2 || net == 0 || std::strlen(digits) != kSpots) return false;
        netId = net;
        for (int i = 0; i < kSpots; ++i) levels[static_cast<size_t>(i)] = static_cast<uint8_t>(digits[i] - '0');
        return true;
    }
};

} // namespace gciv::policy
