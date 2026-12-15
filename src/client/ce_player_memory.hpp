#pragma once

#include "iv_hooks.hpp"

namespace gciv {

struct CePlayerMemory {
    template<typename T>
    static bool Read(uintptr_t address, T& value) {
        return address >= 0x10000u &&
               ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                                 &value, sizeof(value), nullptr) != 0;
    }

    static uintptr_t Unique(const char* pattern) {
        const auto exe = GetModuleHandleW(nullptr);
        const auto hits = PatternScan::FindAll(exe, pattern);
        MEMORY_BASIC_INFORMATION page{};
        if (hits.size() != 1 || !VirtualQuery(reinterpret_cast<void*>(hits[0]), &page, sizeof(page)) ||
            page.AllocationBase != exe || !(page.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                                                           PAGE_EXECUTE_WRITECOPY))) return 0;
        return hits[0];
    }

    static uintptr_t Word(uintptr_t address) {
        uintptr_t value = 0;
        return Read(address, value) ? value : 0;
    }

    static uintptr_t Target(uintptr_t call, uint8_t opcode = 0xe8) {
        uint8_t instruction = 0;
        int32_t displacement = 0;
        if (!Read(call, instruction) || instruction != opcode || !Read(call + 1, displacement)) return 0;
        return call + 5 + displacement;
    }
};

} // namespace gciv
