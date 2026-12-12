#pragma once
#include <cstdint>

namespace gciv {

struct ManifestAttempts {
    uint32_t attempts = 0;
    uint32_t sent = 0;
    uint32_t lastMs = 0;
    int lastError = 0;

    bool Due(uint32_t now) const { return !attempts || now - lastMs >= 300u; }
    bool Exhausted() const { return attempts >= 10u; }

    void Record(uint32_t now, int error) {
        lastMs = now;
        ++attempts;
        if (error) lastError = error;
        else ++sent;
    }
};

} // namespace gciv
