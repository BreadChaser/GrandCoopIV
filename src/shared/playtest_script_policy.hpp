#pragma once

#include <cstdint>
#include <string>

namespace gciv::policy {

// Playtest-only Ctrl+F2: start a story mission script by name (e.g. "brucie1") so a scene can be
// tested without playing up to it. The name comes from a text file next to the plugin.
struct PlaytestScriptPolicy {
    static constexpr size_t MaxName = 31;
    static constexpr uint32_t LoadTimeoutMs = 8000;

    // First line of the file, trimmed and lowercased. Empty when it is not a plain script name
    // (letters, digits, underscore; at most 31 characters).
    static std::string ParseName(const std::string& text) {
        std::string name;
        for (char c : text) {
            if (c == '\r' || c == '\n') break;
            if (c == ' ' || c == '\t') {
                if (name.empty()) continue;
                break;
            }
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
            if (!ok || name.size() >= MaxName) return {};
            name.push_back(c);
        }
        return name;
    }

    static bool TimedOut(uint32_t requestMs, uint32_t nowMs) {
        return requestMs != 0 && nowMs - requestMs >= LoadTimeoutMs;
    }
};

} // namespace gciv::policy
