#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace gciv::policy {

// The room of the scene camera. The game finds it by itself when a scene starts, but on the Partner it often
// does not: people, sofa and cushions stand in the open city. "@SYS:VRM:key", 0: outside.
struct SceneRoom {
    static constexpr uint32_t kLostMs = 250u;   // a cut may leave the camera without a room for a moment
    static constexpr uint32_t kRetryMs = 500u;

    uint32_t hostKey = 0;     // the Host's camera
    uint32_t lostSinceMs = 0, lastSetMs = 0;

    // The game says 0xFFFFFFFF for a camera without a room.
    static constexpr uint32_t Known(uint32_t key) { return key == 0xFFFFFFFFu ? 0u : key; }

    static int Format(char* out, size_t size, uint32_t key) {
        return std::snprintf(out, size, "@SYS:VRM:%X", static_cast<unsigned>(Known(key)));
    }
    // text: without "@SYS:". True: it was ours.
    bool OnMessage(const char* text) {
        unsigned key = 0;
        if (std::strncmp(text, "VRM:", 4) != 0) return false;
        if (std::sscanf(text + 4, "%x", &key) == 1) hostKey = Known(key);
        return true;
    }

    // Partner, while a scene plays. Returns the room to put the camera in, 0: leave it.
    uint32_t Tick(uint32_t ownKey, uint32_t nowMs) {
        if (Known(ownKey) != 0 || hostKey == 0) {
            lostSinceMs = 0;
            return 0;
        }
        if (lostSinceMs == 0) lostSinceMs = nowMs ? nowMs : 1u;
        if (nowMs - lostSinceMs < kLostMs || (lastSetMs != 0 && nowMs - lastSetMs < kRetryMs)) return 0;
        lastSetMs = nowMs ? nowMs : 1u;
        return hostKey;
    }
};

} // namespace gciv::policy
