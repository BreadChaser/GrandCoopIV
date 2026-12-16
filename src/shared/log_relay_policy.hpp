#pragma once

// Which client log lines are copied to the server log, and how they are cut to
// fit one telemetry event. Lets the host read why a remote player's real-Niko
// slot or loader update failed without asking for their log file.

#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace gciv {
namespace policy {

struct LogRelayPolicy {
    static constexpr size_t kMaxQueued = 48;
    static constexpr size_t kChunkChars = 44;
    static constexpr size_t kMaxChunksPerLine = 4;
    static constexpr size_t kLinesPerTick = 2;

    static bool ShouldRelay(const char* line) {
        if (!line) return false;
        static const char* const kPrefixes[] = {
            "RemoteProtagonist", "Loader update", "FirstPerson", "Loader: Payload", "Payload: Grand Coop IV", "Mission camera",
        };
        for (const char* p : kPrefixes) {
            if (std::strncmp(line, p, std::strlen(p)) == 0) return true;
        }
        return false;
    }

    // Splits a line into numbered pieces ("1/2 ...") of at most kChunkChars characters.
    static std::vector<std::string> Chunks(const std::string& line) {
        std::vector<std::string> out;
        if (line.empty()) return out;
        size_t parts = (line.size() + kChunkChars - 1) / kChunkChars;
        if (parts > kMaxChunksPerLine) parts = kMaxChunksPerLine;
        for (size_t i = 0; i < parts; ++i) {
            std::string piece = line.substr(i * kChunkChars, kChunkChars);
            if (parts > 1) piece = std::to_string(i + 1) + "/" + std::to_string(parts) + " " + piece;
            out.push_back(piece);
        }
        return out;
    }
};

} // namespace policy
} // namespace gciv
