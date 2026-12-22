#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>

// Reading memory a game script points to: it may be anything.
namespace gciv {

// Fast portable readable-memory probe for pointers captured outside
// TickCrashGuard (mission .sco native hooks). Rejects user-space-invalid
// ranges and verifies the whole requested span is committed and readable.
inline bool IsReadableMemory(const void* ptr, size_t minBytes) {
    uintptr_t a = reinterpret_cast<uintptr_t>(ptr);
    // Allow full 4GB LAA user address space (GTA IV 1.2.0.59 + FusionFix);
    // reject only the null/low 64KB and top 64KB guard regions.
    if (a < 0x10000u || a >= 0xFFFF0000u) return false;
    if (a + minBytes < a) return false; // wrap
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(ptr, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                           PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if ((mbi.Protect & readable) == 0) return false;
    if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
    uintptr_t regionBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    uintptr_t regionEnd  = regionBase + mbi.RegionSize;
    if (regionEnd < regionBase || regionEnd < a) return false;
    if (regionEnd - a < minBytes) return false;
    return true;
}

inline void CopySafeStr(char* dst, size_t dstSize, const char* src) {
    if (!dst || dstSize == 0) return;
    dst[0] = '\0';
    if (!IsReadableMemory(src, 1)) return;
    size_t i = 0;
    for (; i + 1 < dstSize; ++i) {
        // Re-check when the read crosses into a new 4096-byte page.
        if (i != 0 && ((reinterpret_cast<uintptr_t>(src) + i) & 0xFFFu) == 0 &&
            !IsReadableMemory(src + i, 1)) {
            dst[0] = '\0';
            return;
        }
        unsigned char c = static_cast<unsigned char>(src[i]);
        if (c == 0) break;
        if (c < 0x20 || c > 0x7E) { dst[0] = '\0'; return; }
        dst[i] = static_cast<char>(c);
    }
    dst[i] = '\0';
}

} // namespace gciv
