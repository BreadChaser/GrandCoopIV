#pragma once

#include <cstdint>
#include <string>

namespace gciv::policy {

// The Host leaves a scene first. An objective or tip he gets then is lost on a Partner who still watches it,
// so the newest one is kept and shown when his scene is over, unless it is old news by then.
class LateText {
public:
    static constexpr uint32_t kFreshMs = 20000;

    // True: kept for later, do not show it now.
    bool Keep(bool inScene, const char* key, uint32_t durationMs, uint32_t nowMs) {
        if (!inScene) {
            key_.clear(); // this one is newer
            return false;
        }
        key_ = key;
        durationMs_ = durationMs;
        sinceMs_ = nowMs;
        return true;
    }

    // Every tick; true once, when it is time to show the kept text.
    bool Take(bool inScene, uint32_t nowMs, std::string& key, uint32_t& durationMs) {
        if (inScene || key_.empty()) return false;
        key = key_;
        durationMs = durationMs_;
        key_.clear();
        return nowMs - sinceMs_ < kFreshMs;
    }

    void Clear() { key_.clear(); }

private:
    std::string key_;
    uint32_t durationMs_ = 0, sinceMs_ = 0;
};

} // namespace gciv::policy
