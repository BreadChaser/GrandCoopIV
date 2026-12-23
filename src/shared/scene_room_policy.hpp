#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace gciv::policy {

// The room of the scene camera. The game finds it by itself when a scene starts, but on the Partner it often
// does not: people, sofa and cushions stand in the open city. "@SYS:VRM:key:scene", key 0: outside.
struct SceneRoom {
    static constexpr uint32_t kLostMs = 250u;   // a cut may leave the camera without a room for a moment
    static constexpr uint32_t kRetryMs = 500u;

    uint32_t hostKey = 0;     // the Host's camera, in the scene hostScene; he may be one scene ahead
    uint32_t hostScene = 0;
    uint32_t lostSinceMs = 0, lastSetMs = 0;

    // The game says 0xFFFFFFFF for a camera without a room.
    static constexpr uint32_t Known(uint32_t key) { return key == 0xFFFFFFFFu ? 0u : key; }

    static uint32_t Scene(const char* name) {
        uint32_t h = 2166136261u;
        for (; *name; ++name) h = (h ^ static_cast<uint8_t>(*name >= 'A' && *name <= 'Z' ? *name + 32 : *name)) * 16777619u;
        return h;
    }

    static int Format(char* out, size_t size, uint32_t key, uint32_t scene) {
        return std::snprintf(out, size, "@SYS:VRM:%X:%X", static_cast<unsigned>(Known(key)), static_cast<unsigned>(scene));
    }
    // text: without "@SYS:". True: it was ours.
    bool OnMessage(const char* text) {
        unsigned key = 0, scene = 0;
        if (std::strncmp(text, "VRM:", 4) != 0) return false;
        if (std::sscanf(text + 4, "%x:%x", &key, &scene) == 2) {
            hostKey = Known(key);
            hostScene = scene;
        }
        return true;
    }

    // Partner, while a scene plays. Returns the room to put the camera in, 0: leave it.
    uint32_t Tick(uint32_t ownKey, uint32_t scene, uint32_t nowMs) {
        if (Known(ownKey) != 0 || hostKey == 0 || hostScene != scene) {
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
