#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace gciv::policy {

// The game gives every vehicle it creates random optional parts (a truck's box, a roof rack, a taxi's sign)
// and a paint scheme, so a copy looked different. "@SYS:VXT:net.parts.paint,net.parts.paint,..."
struct VehicleExtras {
    static constexpr int kParts = 9; // numbered from 1
    static constexpr size_t kPerMessage = 3;

    uint32_t netId = 0;
    uint16_t parts = 0; // bit n: part n is on
    int paint = -1;     // -1: this model has none

    bool Same(const VehicleExtras& o) const { return netId == o.netId && parts == o.parts && paint == o.paint; }

    static std::string Encode(const std::vector<VehicleExtras>& cars) {
        std::string out = "VXT:";
        for (const auto& c : cars) {
            char one[24];
            std::snprintf(one, sizeof(one), "%s%X.%X.%d", out.back() == ':' ? "" : ",", static_cast<unsigned>(c.netId),
                          static_cast<unsigned>(c.parts), c.paint);
            out += one;
        }
        return out;
    }

    static std::vector<VehicleExtras> Decode(const char* text) {
        std::vector<VehicleExtras> out;
        if (std::strncmp(text, "VXT:", 4) != 0) return out;
        for (const char* at = text + 4; at && *at && out.size() < kPerMessage;) {
            unsigned net = 0, parts = 0;
            int paint = -1;
            if (std::sscanf(at, "%X.%X.%d", &net, &parts, &paint) == 3 && net != 0 && paint >= -1 && paint < 32) {
                out.push_back({net, static_cast<uint16_t>(parts & 0x3FEu), paint});
            }
            at = std::strchr(at, ',');
            if (at) ++at;
        }
        return out;
    }
};

} // namespace gciv::policy
