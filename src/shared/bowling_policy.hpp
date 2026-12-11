#pragma once

#include <array>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <cstdio>

namespace gciv::policy {

struct BowlingProp {
    static constexpr uint32_t Pin = 0xF4A206E4u;
    static constexpr uint32_t Ball = 0x90FA92C6u;
    static constexpr uint32_t ExpiryMs = 1500u;
    static constexpr float Radius = 45.0f;

    struct Pose {
        float x = 0, y = 0, z = 0;
        std::array<float, 4> rotation{0, 0, 0, 1};
        uint32_t room = 0;
        bool visible = true;

        bool Near(float otherX, float otherY, float otherZ) const {
            const float dx = x - otherX, dy = y - otherY, dz = z - otherZ;
            return dx * dx + dy * dy + dz * dz <= Radius * Radius;
        }

        bool Changed(const Pose& old) const {
            const float dx = x - old.x, dy = y - old.y, dz = z - old.z;
            float dot = 0.0f;
            for (size_t i = 0; i < rotation.size(); ++i) dot += rotation[i] * old.rotation[i];
            // q and -q represent the same rotation.
            return room != old.room || visible != old.visible ||
                   dx * dx + dy * dy + dz * dz >= 0.0009f || std::fabs(dot) < 0.99985f;
        }

        bool NormalizeRotation() {
            float lengthSq = 0.0f;
            for (float value : rotation) lengthSq += value * value;
            if (!(lengthSq >= 0.95f && lengthSq <= 1.05f)) return false;
            const float length = std::sqrt(lengthSq);
            for (float& value : rotation) value /= length;
            return true;
        }

        void Format(char* output, size_t size) const {
            std::snprintf(output, size, "@SYS:BPO:%08X:%04X%04X%04X%04X", room,
                          Pack(rotation[0]), Pack(rotation[1]), Pack(rotation[2]), Pack(rotation[3]));
        }

        bool Parse(const char* body) {
            // Fixed-width fields allow the whole pose to travel in a single
            // existing CoopCmd. Invalid or truncated snapshots are dropped.
            if (std::strlen(body) != 25 || body[8] != ':') return false;
            if (!Hex(body, 8, room)) return false;
            for (size_t i = 0; i < rotation.size(); ++i) {
                uint32_t value = 0;
                if (!Hex(body + 9 + i * 4, 4, value)) return false;
                rotation[i] = static_cast<float>(static_cast<int>(value) - 32768) / 32767.0f;
            }
            return NormalizeRotation();
        }

    private:
        static unsigned Pack(float value) {
            return static_cast<unsigned>(32768 + std::lround(value * 32767.0f));
        }

        static bool Hex(const char* input, size_t size, uint32_t& value) {
            value = 0;
            for (size_t i = 0; i < size; ++i) {
                const char c = input[i];
                if (c >= '0' && c <= '9') value = (value << 4) + (c - '0');
                else if (c >= 'A' && c <= 'F') value = (value << 4) + (c - 'A' + 10);
                else return false;
            }
            return true;
        }
    };
};

struct BowlingScore {
    struct Row {
        // Horizontal positions in the native scorecard distinguish successive
        // throws, including equal rolls and the bonus rolls in frame ten.
        std::array<char, 100> rolls{};
        int total = -1;
        bool operator==(const Row& other) const {
            return rolls == other.rolls && total == other.total;
        }
    };

    std::array<Row, 2> rows{};

    void Observe(const char* key, float x, float y, int number) {
        if (!(x >= 0.10f && x <= 1.0f && y >= 0.10f && y <= 0.55f)) return;
        auto& row = rows[y > 0.34f ? 1 : 0];
        const bool numeric = std::strcmp(key, "TEN_PIN_04") == 0;
        if (x > 0.9f) {
            if (numeric && number >= 0 && number <= 300) row.total = number;
            return;
        }
        // The board also draws column numbers and running frame totals with
        // TEN_PIN_04. Only the throws occupy the two light-coloured strips.
        const float rollY = y > 0.34f ? 0.39f : 0.152f;
        if (std::fabs(y - rollY) > 0.04f) return;
        char mark = 0;
        if (numeric && number >= 0 && number <= 9) mark = static_cast<char>('0' + number);
        else if (std::strcmp(key, "TEN_PIN_23") == 0) mark = 'X';
        else if (std::strcmp(key, "TEN_PIN_24") == 0) mark = '-';
        else if (std::strcmp(key, "TEN_PIN_25") == 0) mark = '/';
        if (mark != 0) row.rolls[static_cast<size_t>(std::lround(x * 100.f))] = mark;
    }
};

} // namespace gciv::policy
