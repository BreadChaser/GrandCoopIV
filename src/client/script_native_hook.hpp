#pragma once

#include "iv_hooks.hpp"

#include <cstddef>
#include <cstring>

namespace gciv::native_hook {

inline constexpr uint32_t kStubMagic   = 0x56494347u; // "GCIV"
inline constexpr uint32_t kStubVersion = 1u;

// Allocated ONCE per hooked native in persistent VirtualAlloc(RWX) memory and
// NEVER freed for the lifetime of GTAIV.exe, because GTA IV's .sco scrProgram
// caches native function pointers in m_pNatives[] when scripts load.
struct PersistentHookStub {
    uint32_t magic;       // +0x00
    uint32_t version;     // +0x04
    uint32_t origHandler; // +0x08
    uint32_t detourFn;    // +0x0C (atomically set to 0 on DLL unload!)
    uint8_t  code[32];    // +0x10 (entry point stored in GTA IV native table)
};

struct HookSlot {
    PersistentHookStub*    stub = nullptr;
    IVHooks::NativeHandler orig = nullptr;
};

inline PersistentHookStub* TryReuseExistingStub(uint32_t curAddr) {
    if (curAddr < 0x10000u) return nullptr;
    uintptr_t baseAddr = static_cast<uintptr_t>(curAddr) - offsetof(PersistentHookStub, code);
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(baseAddr), &mbi, sizeof(mbi))) return nullptr;
    if (mbi.State != MEM_COMMIT) return nullptr;
    DWORD prot = mbi.Protect & 0xFFu;
    if (prot != PAGE_EXECUTE_READWRITE && prot != PAGE_EXECUTE_READ && prot != PAGE_READWRITE) return nullptr;
    auto* cand = reinterpret_cast<PersistentHookStub*>(baseAddr);
    if (cand->magic == kStubMagic && cand->version == kStubVersion && cand->origHandler != 0) {
        return cand;
    }
    return nullptr;
}

inline PersistentHookStub* AllocPersistentStub(uint32_t origHandler, uint32_t detourFn) {
    auto* stub = reinterpret_cast<PersistentHookStub*>(
        VirtualAlloc(nullptr, sizeof(PersistentHookStub), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!stub) return nullptr;
    stub->magic       = kStubMagic;
    stub->version     = kStubVersion;
    stub->origHandler = origHandler;
    stub->detourFn    = detourFn;

    // 17-byte x86 tail-call trampoline (clobbers only caller-saved EAX):
    //   A1 <detourAddr>     mov eax, [stub->detourFn]
    //   85 C0               test eax, eax
    //   74 02               je +2
    //   FF E0               jmp eax
    //   FF 25 <origAddr>    jmp dword ptr [stub->origHandler]
    uint32_t detourAddr = reinterpret_cast<uint32_t>(&stub->detourFn);
    uint32_t origAddr   = reinterpret_cast<uint32_t>(&stub->origHandler);
    uint8_t* c = stub->code;
    c[0]  = 0xA1; std::memcpy(c + 1, &detourAddr, 4);
    c[5]  = 0x85; c[6]  = 0xC0;
    c[7]  = 0x74; c[8]  = 0x02;
    c[9]  = 0xFF; c[10] = 0xE0;
    c[11] = 0xFF; c[12] = 0x25; std::memcpy(c + 13, &origAddr, 4);
    FlushInstructionCache(GetCurrentProcess(), stub->code, 17);
    return stub;
}

inline void Install(HookSlot& hook, uint32_t hash, IVHooks::NativeHandler detour) {
    auto& hooks = IVHooks::Instance();
    uint32_t* slot = hooks.FindNativeTableSlot(hash);
    if (!slot || *slot == 0) return;

    PersistentHookStub* stub = TryReuseExistingStub(*slot);
    if (stub) {
        auto orig = reinterpret_cast<IVHooks::NativeHandler>(stub->origHandler);
        hooks.CacheNativeHandler(hash, orig);
        hook.stub = stub;
        hook.orig = orig;
        InterlockedExchange(reinterpret_cast<volatile LONG*>(&stub->detourFn),
                            reinterpret_cast<LONG>(detour));
        return;
    }

    IVHooks::NativeHandler orig = hooks.GetNativeHandler(hash);
    if (!orig || *slot != reinterpret_cast<uint32_t>(orig)) {
        GCIV_LOG("ScriptEnvSync: Slot mismatch for 0x%08X (slot=0x%08X orig=0x%08X) - skipping",
                 hash, *slot, reinterpret_cast<uint32_t>(orig));
        return;
    }

    stub = AllocPersistentStub(reinterpret_cast<uint32_t>(orig), reinterpret_cast<uint32_t>(detour));
    if (!stub) return;

    hooks.CacheNativeHandler(hash, orig);
    hook.stub = stub;
    hook.orig = orig;
    *slot = reinterpret_cast<uint32_t>(stub->code);
}

inline PersistentHookStub* InstallCallSite(uint8_t* call, uint32_t original) {
    if (call[0] != 0xE8) return nullptr;
    const uint32_t next = reinterpret_cast<uint32_t>(call + 5);
    uint32_t displacement = 0;
    std::memcpy(&displacement, call + 1, sizeof(displacement));
    const uint32_t target = next + displacement;
    if (target != original) {
        auto* stub = TryReuseExistingStub(target);
        return stub && stub->origHandler == original ? stub : nullptr;
    }

    auto* stub = AllocPersistentStub(original, 0);
    if (!stub) return nullptr;
    DWORD oldProtection = 0;
    if (!VirtualProtect(call, 5, PAGE_EXECUTE_READWRITE, &oldProtection)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        return nullptr;
    }
    displacement = reinterpret_cast<uint32_t>(stub->code) - next;
    std::memcpy(call + 1, &displacement, sizeof(displacement));
    FlushInstructionCache(GetCurrentProcess(), call, 5);
    VirtualProtect(call, 5, oldProtection, &oldProtection);
    return stub;
}

} // namespace gciv::native_hook
