#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace gciv::policy {

// GTA IV keeps the screensaver away by sending itself a key press through SendInput every 96 s, and
// the key it sends is F8 (never released). F8 is also the co-op ride key, so a Partner who touched
// nothing was teleported to the Host or put into a car. The game's key is changed to F15, which
// nothing uses and which keeps the screen awake just as well.
struct KeepAwakeKeyPolicy {
    static constexpr uint8_t kGameKey = 0x77;  // VK_F8
    static constexpr uint8_t kNewKey  = 0x7E;  // VK_F15
    static constexpr size_t  kKeyOffset = 12;  // of the key byte within the code below

    // Filling in the INPUT struct: type = keyboard, key = F8, flags = 0.
    // Returns the offset of the key byte in `code`, or `size` when it is not there exactly once.
    static size_t FindKeyByte(const uint8_t* code, size_t size) {
        static constexpr uint8_t kCode[] = {
            0xC7, 0x44, 0x24, 0x04, 0x01, 0x00, 0x00, 0x00,
            0xC7, 0x44, 0x24, 0x08, kGameKey, 0x00, 0x00, 0x00,
            0xC7, 0x44, 0x24, 0x0C, 0x00, 0x00, 0x00, 0x00};
        size_t found = size;
        for (size_t i = 0; i + sizeof(kCode) <= size; ++i) {
            if (code[i] != kCode[0] || std::memcmp(code + i, kCode, sizeof(kCode)) != 0) continue;
            if (found != size) return size;
            found = i + kKeyOffset;
        }
        return found;
    }
};

} // namespace gciv::policy
