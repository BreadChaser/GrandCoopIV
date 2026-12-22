#pragma once

#include "../shared/keep_awake_key_policy.hpp"
#include "iv_hooks.hpp"

namespace gciv {

// Applies KeepAwakeKeyPolicy to the running game. Left in place on unload: the new key is harmless,
// and a reloaded payload simply finds nothing left to change.
inline void InstallKeepAwakeKey() {
    using P = policy::KeepAwakeKeyPolicy;
    const uintptr_t exe = IVHooks::Instance().GetExeBase();
    if (!exe) return;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exe);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(exe + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* text = IMAGE_FIRST_SECTION(nt);   // .text comes first
    auto* code = reinterpret_cast<uint8_t*>(exe + text->VirtualAddress);
    const size_t size = text->Misc.VirtualSize;
    const size_t at = P::FindKeyByte(code, size);
    if (at == size) {
        GCIV_LOG("KeepAwakeKey: game code not found (already changed, or an unknown build)");
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(code + at, 1, PAGE_EXECUTE_READWRITE, &old)) return;
    code[at] = P::kNewKey;
    VirtualProtect(code + at, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), code + at, 1);
    GCIV_LOG("KeepAwakeKey: the game no longer presses F8 by itself");
}

} // namespace gciv
