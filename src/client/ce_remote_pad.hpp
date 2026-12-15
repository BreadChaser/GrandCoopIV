#pragma once

#include "ce_player_memory.hpp"
#include "../shared/remote_protagonist_policy.hpp"

namespace gciv {

// Optional loader export. Older ASIs can still run the payload with the proxy.
using BindRemotePad = bool (__cdecl*)(uintptr_t table, int local, int remote, uintptr_t info);

#ifndef GCIV_PAYLOAD_DLL
// CE's ped lookup tail-jumps to a getter that ignores the ped and uses the
// local index. Keep CE's network flags intact. The ASI outlives both the payload
// and any parked player. Never point game code at a reloadable DLL.
class CeRemotePad : private CePlayerMemory {
    using Policy = policy::RemoteProtagonistPolicy;
    using Getter = uintptr_t (__cdecl*)();
    using Lookup = uintptr_t (__thiscall*)(uintptr_t);
    using ProcessInput = bool (__thiscall*)(uintptr_t);
    inline static uintptr_t table_, lookup_, getter_, live_, neutral_;
    inline static uintptr_t process_, method_;
    inline static bool attempted_ = false;
    inline static DWORD context_ = TLS_OUT_OF_INDEXES;
    using Binding = Policy::PadBinding;
    static_assert(std::atomic<Binding>::is_always_lock_free);
    inline static std::atomic<Binding> binding_{Binding{}};

    static bool IsRemote(uintptr_t ped, Binding binding) {
        if (!binding.handle || !ped) return false;
        const auto resolved = reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(binding.handle));
        if (resolved != ped) return false;
        const auto* slots = reinterpret_cast<const uintptr_t*>(table_);
        const auto info = *reinterpret_cast<const uintptr_t*>(ped + 0x228);
        if (!info || info != binding.owner || slots[1] != info) return false;
        return Policy::RouteNeutralPad(ped, resolved, info, binding.owner, slots[0], slots[1],
            *reinterpret_cast<const uintptr_t*>(info + 0x598),
            *reinterpret_cast<const uint8_t*>(info + 0x4e6));
    }

    // CE's aim and fire helpers first fetch the LOCAL ped, even inside
    // another player's task. Scope only these pad reads to the remote update.
    __attribute__((force_align_arg_pointer)) static bool __fastcall Process(uintptr_t ped) {
        void* previous = TlsGetValue(context_);
        const auto binding = binding_.load(std::memory_order_acquire);
        TlsSetValue(context_, IsRemote(ped, binding) ? reinterpret_cast<void*>(ped) : nullptr);
        const bool result = reinterpret_cast<ProcessInput>(process_)(ped);
        TlsSetValue(context_, previous);
        return result;
    }

    // EAX is CE's only modified general register. Keep registers and incoming flags
    // intact even for callers optimized across the original function boundary.
    static uintptr_t __fastcall Select(uintptr_t ped) asm("GCIV_SelectPad")
        __attribute__((used, force_align_arg_pointer));

    __attribute__((naked)) static void Entry() {
        asm("pushfl\n\t"
            "pushl %edx\n\t"
            "pushl %ecx\n\t"
            "call GCIV_SelectPad\n\t"
            "popl %ecx\n\t"
            "popl %edx\n\t"
            "popfl\n\t"
            "ret");
    }

    static bool Resolve() {
        const auto task = Unique("C7 47 74 00 00 00 00 8B CE E8 ? ? ? ? F3 0F 10 47 78 57 51");
        const auto lookup = Unique("80 B9 18 02 00 00 00 75 0D 80 B9 19 02 00 00 00 0F 85 ? ? ? ? 33 C0 C3");
        const auto getter = Unique("A1 ? ? ? ? 83 F8 FF 74 31 8B 04 85 ? ? ? ? 85 C0 74 26 "
            "83 B8 C8 04 00 00 00 75 1D 83 B8 98 05 00 00 00 74 14 8B 80 98 05 00 00 "
            "83 B8 70 0A 00 00 01 B8 ? ? ? ? 75 05 B8 ? ? ? ? C3");
        // The device loop polls only the first two pads. Its end pointer
        // is the control-off pad. The subsequent call copies device metadata.
        const auto poll = Unique("BE ? ? ? ? 8D 49 00 8B CE E8 ? ? ? ? 81 C6 84 3A 00 00 "
                                 "81 FE ? ? ? ? 7C EB 68 ? ? ? ? B9 ? ? ? ? E8");
        const auto metadata = Unique("8B 54 24 04 0F B6 82 89 32 00 00 88 81 89 32 00 00 "
            "0F B6 82 8B 32 00 00 88 81 8B 32 00 00 0F B6 82 8D 32 00 00 88 81 8D 32 00 00 "
            "0F B6 82 8C 32 00 00 88 81 8C 32 00 00 C2 04 00");
        if (!task || !lookup || !getter || !poll || !metadata || Target(task + 9) != lookup ||
            Target(poll + 0x27) != metadata ||
            lookup + 0x16 + Word(lookup + 0x12) != getter) return false;
        const auto table = Word(getter + 13);
        const auto live = Word(getter + 0x35), neutral = Word(getter + 0x3c);
        if (!table || !live || neutral != live + 2 * 0x3a84 || Word(poll + 1) != live ||
            Word(poll + 0x17) != neutral || Word(poll + 0x1e) != live ||
            Word(poll + 0x23) != neutral) return false;
        const auto ctor = Unique("56 57 FF 74 24 10 8B F9 FF 74 24 10 E8 ? ? ? ? "
                                 "8D 8F 70 0E 00 00 C7 07 ? ? ? ? E8");
        const auto process = Unique("55 8B EC 83 E4 F0 83 EC 34 53 56 8B F1 57 80 BE 18 02 00 00 00 "
                                    "74 0D 80 BE 19 02 00 00 00 0F 85 ? ? ? ? 83 3D");
        const auto base = Unique("56 8B F1 E8 ? ? ? ? 8B 8E 2C 02 00 00 85 C9 74 06 8B 01 56 FF 50 04");
        if (!ctor || !process || !base || Word(Word(ctor + 0x19) + 0x74) != process ||
            Target(process + 0x24 + Word(process + 0x20)) != base ||
            Target(process + 0x211) != base || Target(process + 0x21f) != lookup) return false;
        context_ = TlsAlloc();
        if (context_ == TLS_OUT_OF_INDEXES) return false;
        process_ = process;
        method_ = Word(ctor + 0x19) + 0x74;
        table_ = table;
        getter_ = getter;
        live_ = live;
        neutral_ = neutral;
        lookup_ = lookup;
        return true;
    }

    static bool InstallContext() {
        const auto hook = reinterpret_cast<uintptr_t>(&Process);
        if (Word(method_) == hook) return true;
        auto* slot = reinterpret_cast<LONG*>(method_);
        DWORD old = 0;
        if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) return false;
        const uintptr_t observed = InterlockedCompareExchange(slot, hook, process_);
        return VirtualProtect(slot, sizeof(*slot), old, &old) && observed == process_ && Word(method_) == hook;
    }

    static bool Install() {
        // CE .59 at 0xA2AC00 starts with a seven-byte CMP, then JNE at +7.
        // Change only bytes 0..4 in the aligned exchange. A thread past the
        // original CMP must still see its complete branch at +7.
        const uintptr_t branch = lookup_;
        if (branch & 7) return false;
        constexpr LONG64 before = 0x750000000218b980ll;
        const uintptr_t displacement = reinterpret_cast<uintptr_t>(&Entry) - (branch + 5);
        const auto after = static_cast<LONG64>((before & 0xffffff0000000000ull) |
                                               (uint64_t(displacement) << 8) | 0xe9);
        auto* code = reinterpret_cast<LONG64*>(branch);
        if (*code == after) return true;
        if (*code != before) return false;
        HMODULE pinned = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(&Entry), &pinned)) return false;
        DWORD old = 0;
        if (!VirtualProtect(code, sizeof(*code), PAGE_EXECUTE_READWRITE, &old)) return false;
        const auto observed = InterlockedCompareExchange64(code, after, before);
        const bool restored = VirtualProtect(code, sizeof(*code), old, &old);
        const bool flushed = FlushInstructionCache(GetCurrentProcess(), code, sizeof(*code));
        if (observed == before) GCIV_LOG("RemoteProtagonist: pad lookup patched");
        return flushed && restored && observed == before && *code == after;
    }

public:
    // GuardedTick can recover via longjmp, bypassing a normal return.
    static void BeginFrame() {
        if (context_ != TLS_OUT_OF_INDEXES && TlsGetValue(context_)) TlsSetValue(context_, nullptr);
    }

    static bool Bind(uintptr_t table, int local, int remote, uintptr_t info) {
        // Bind is the sole writer, called on the game thread. Cache only
        // executable state and verify each payload's table separately.
        if (!attempted_) {
            attempted_ = true;
            if (!Resolve()) GCIV_LOG("RemoteProtagonist: pad resolution failed");
        }
        if (!lookup_ || table != table_) return false;
        const auto me = reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(local));
        const auto lookup = reinterpret_cast<Lookup>(lookup_);
        if (!me || Word(me) + 0x74 != method_ || !Install() || !InstallContext() ||
            lookup(me) != live_) return false;
        auto existing = binding_.load(std::memory_order_acquire);
        if (existing.handle) {
            const auto ped = reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(existing.handle));
            if (existing.DropStale(IsRemote(ped, existing))) binding_.store(existing, std::memory_order_release);
        }
        if (!remote) return !info;
        const auto obj = reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(remote));
        if (!obj || obj == me || !info || Word(table + 4) != info || Word(table) == info ||
            Word(obj + 0x228) != info || Word(info + 0x598) != obj ||
            !existing.Accepts(remote, info)) return false;
        if (!existing.handle) binding_.store({remote, info}, std::memory_order_release);
        return lookup(obj) == neutral_;
    }
};

inline uintptr_t __fastcall CeRemotePad::Select(uintptr_t ped) {
    const auto binding = binding_.load(std::memory_order_acquire);
    if (IsRemote(ped, binding)) return neutral_;
    // Mirror the two verified flag tests for all unrelated callers.
    const auto* flags = reinterpret_cast<const uint8_t*>(ped + 0x218);
    if (flags[0] || !flags[1]) return 0;
    const auto context = reinterpret_cast<uintptr_t>(TlsGetValue(context_));
    if (context && Policy::RemoteTaskReadsLocal(IsRemote(context, binding),
            *reinterpret_cast<const uintptr_t*>(ped + 0x228),
            *reinterpret_cast<const uintptr_t*>(table_))) return neutral_;
    return reinterpret_cast<Getter>(getter_)();
}

extern "C" __declspec(dllexport) bool __cdecl GCIV_BindRemotePadV1(
    uintptr_t table, int local, int remote, uintptr_t info) {
    return CeRemotePad::Bind(table, local, remote, info);
}
#endif

} // namespace gciv
