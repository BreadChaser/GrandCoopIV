#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace gciv::policy {

// The Host names the peds that no longer exist in his game. Without it the Partner's copy of a vanished
// enemy stayed for seconds, still fighting, and every hit on it was lost. "@SYS:PGN:id,id,..."
struct GonePeds {
    static constexpr size_t kPerMessage = 6;

    static std::string Encode(const std::vector<uint32_t>& ids) {
        std::string out = "PGN:";
        for (size_t i = 0; i < ids.size() && i < kPerMessage; ++i) {
            char one[12];
            std::snprintf(one, sizeof(one), "%s%X", i ? "," : "", static_cast<unsigned>(ids[i]));
            out += one;
        }
        return out;
    }

    static std::vector<uint32_t> Decode(const char* text) {
        std::vector<uint32_t> out;
        if (std::strncmp(text, "PGN:", 4) != 0) return out;
        for (const char* at = text + 4; *at && out.size() < kPerMessage;) {
            char* end = nullptr;
            const unsigned long id = std::strtoul(at, &end, 16);
            if (end == at) break;
            if (id != 0 && id <= 0xFFFFFFFFul) out.push_back(static_cast<uint32_t>(id));
            if (*end != ',') break;
            at = end + 1;
        }
        return out;
    }
};

} // namespace gciv::policy
