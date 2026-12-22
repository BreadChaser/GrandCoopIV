#undef NDEBUG
#include "../src/shared/keep_awake_key_policy.hpp"

#include <cassert>
#include <vector>

using P = gciv::policy::KeepAwakeKeyPolicy;

int main() {
    // The bytes at 0x008F5159 of GTAIV.exe 1.2.0.59.
    const std::vector<uint8_t> game = {
        0x3B, 0x05, 0x94, 0x35, 0x17, 0x01, 0x73, 0x44,
        0xC7, 0x44, 0x24, 0x04, 0x01, 0x00, 0x00, 0x00, 0xC7, 0x44, 0x24, 0x08, 0x77, 0x00, 0x00, 0x00,
        0xC7, 0x44, 0x24, 0x0C, 0x00, 0x00, 0x00, 0x00, 0xC7, 0x44, 0x24, 0x10, 0x00, 0x00, 0x00, 0x00};
    const size_t at = P::FindKeyByte(game.data(), game.size());
    assert(at == 20 && game[at] == P::kGameKey);

    std::vector<uint8_t> patched = game;      // second install (hot reload): nothing left to do
    patched[at] = P::kNewKey;
    assert(P::FindKeyByte(patched.data(), patched.size()) == patched.size());

    std::vector<uint8_t> twice = game;        // ambiguous: hands off
    twice.insert(twice.end(), game.begin(), game.end());
    assert(P::FindKeyByte(twice.data(), twice.size()) == twice.size());
    assert(P::FindKeyByte(game.data(), 10) == 10);
    return 0;
}
