#pragma once

// Clean-room Windows x86 tick crash guard.
//
// 32-bit MinGW has no MSVC __try/__except, so this pairs a Vectored Exception
// Handler (AddVectoredExceptionHandler) with a thread-local jmp_buf: when a
// handled fault lands on the exact thread currently inside GuardedTick(...),
// the handler records the fault details, logs them through CrashThrottlePolicy
// (at most one log per 2000ms), clears the guard state and longjmps cleanly
// back into GuardedTick so the game keeps running instead of crashing to
// desktop. Faults on any other thread are passed through untouched.
//
// The handler MUST be unregistered (Unregister) before the payload DLL is
// unloaded or hot-reloaded, or the game will call into freed code.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <csetjmp>
#include <cstdint>

#include "../shared/sync_policies.hpp"
#include "iv_hooks.hpp"

namespace gciv {

struct TickFaultReport {
    DWORD     code = 0;
    uintptr_t eip = 0;
    uintptr_t faultAddr = 0;
    uint32_t  lastNative = 0;
    char      phase[32]{};
};

class TickCrashGuard {
public:
    using FaultReport = TickFaultReport;
    static TickCrashGuard& Instance() {
        static TickCrashGuard inst;
        return inst;
    }

    // Registers the vectored handler exactly once; safe to call repeatedly.
    bool Register() {
        if (handle_ != nullptr) return true;
        handle_ = AddVectoredExceptionHandler(1, VectoredHandler);
        if (handle_ == nullptr) {
            GCIV_LOG("CRASH GUARD: AddVectoredExceptionHandler failed (err=%lu)",
                     static_cast<unsigned long>(GetLastError()));
        } else {
            GCIV_LOG("CRASH GUARD: vectored exception handler registered.");
        }
        return handle_ != nullptr;
    }

    // Removes the vectored handler; must run before DLL unload/hot-reload.
    void Unregister() {
        if (handle_ != nullptr) {
            UnregisterSilent();
            GCIV_LOG("CRASH GUARD: vectored exception handler unregistered.");
        }
    }

    // Detach-path variant: removes the handler without touching the logger
    // (safe to call from DllMain's DLL_PROCESS_DETACH).
    void UnregisterSilent() noexcept {
        armedThreadId_.store(0, std::memory_order_release);
        if (handle_ != nullptr) {
            RemoveVectoredExceptionHandler(handle_);
            handle_ = nullptr;
        }
    }

    bool IsTickPaused(uint32_t nowMs) const {
        return throttle_.IsTickPaused(nowMs);
    }

    bool ConsumeFaultReport(FaultReport& out) {
        if (!hasFaultReport_.exchange(false, std::memory_order_acq_rel)) return false;
        out = lastFault_;
        return true;
    }

    // Runs `fn` on the calling thread with fault recovery. Only faults on this
    // exact thread, while inside this call, are caught. Avoids thread_local /
    // MinGW emutls so hot-reload FreeLibrary never leaves dangling TLS entries.
    template <typename Fn>
    void GuardedTick(Fn fn) {
        const uint32_t nowMs = GetTickCount();

        // Post-burst cooldown: >=10 consecutive faulted ticks pause mod ticks.
        if (throttle_.IsTickPaused(nowMs)) return;

        // Re-entrancy / single-tick-thread guard.
        DWORD expected = 0;
        const DWORD tid = GetCurrentThreadId();
        if (!armedThreadId_.compare_exchange_strong(expected, tid, std::memory_order_acq_rel)) {
            return;
        }

        if (setjmp(jmp_) == 0) {
            fn();
            armedThreadId_.store(0, std::memory_order_release);
            throttle_.NoteSuccess();
        } else {
            // Fault recovery: the handler already recorded details, throttled
            // the log, noted the fault burst and cleared armedThreadId_.
        }
    }

private:
    static bool IsHandledFaultCode(DWORD code) {
        switch (code) {
            case EXCEPTION_ACCESS_VIOLATION:
            case EXCEPTION_INT_DIVIDE_BY_ZERO:
            case EXCEPTION_ILLEGAL_INSTRUCTION:
            case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
                return true;
            default:
                return false;
        }
    }

    static LONG WINAPI VectoredHandler(PEXCEPTION_POINTERS ep) {
        if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        // Only intercept faults on the exact thread currently inside GuardedTick.
        const DWORD armedTid = armedThreadId_.load(std::memory_order_acquire);
        if (armedTid == 0 || GetCurrentThreadId() != armedTid) {
            return EXCEPTION_CONTINUE_SEARCH;
        }
        if (!IsHandledFaultCode(ep->ExceptionRecord->ExceptionCode)) {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        const DWORD    code = ep->ExceptionRecord->ExceptionCode;
        const uint32_t nowMs = GetTickCount();
        const uintptr_t eip = static_cast<uintptr_t>(ep->ContextRecord->Eip);

        uintptr_t faultAddr = 0;
        if (code == EXCEPTION_ACCESS_VIOLATION &&
            ep->ExceptionRecord->NumberParameters >= 2) {
            faultAddr = static_cast<uintptr_t>(ep->ExceptionRecord->ExceptionInformation[1]);
        }

        throttle_.NoteFault(nowMs);
        lastFault_.code = code;
        lastFault_.eip = eip;
        lastFault_.faultAddr = faultAddr;
        lastFault_.lastNative = IVHooks::Instance().GetLastNativeHash();
        const char* ph = IVHooks::Instance().GetTickPhase();
        std::snprintf(lastFault_.phase, sizeof(lastFault_.phase), "%s", ph ? ph : "?");
        hasFaultReport_.store(true, std::memory_order_release);
        if (throttle_.AllowLog(nowMs)) {
            const DWORD eax = ep->ContextRecord->Eax;
            const DWORD ecx = ep->ContextRecord->Ecx;
            const DWORD edx = ep->ContextRecord->Edx;
            const DWORD esp = ep->ContextRecord->Esp;
            GCIV_LOG("CRASH GUARD: recovered fault code=0x%08lX eip=0x%08lX addr=0x%08lX eax=0x%08lX ecx=0x%08lX edx=0x%08lX esp=0x%08lX phase='%s' nat=0x%08X - tick abandoned, game continues",
                     static_cast<unsigned long>(code),
                     static_cast<unsigned long>(eip),
                     static_cast<unsigned long>(faultAddr),
                     static_cast<unsigned long>(eax),
                     static_cast<unsigned long>(ecx),
                     static_cast<unsigned long>(edx),
                     static_cast<unsigned long>(esp),
                     lastFault_.phase,
                     lastFault_.lastNative);
        }

        // Clear guard state before leaving this thread's fault context.
        armedThreadId_.store(0, std::memory_order_release);
        longjmp(jmp_, 1);
        // Not reached.
    }

    PVOID handle_ = nullptr;
    inline static std::atomic<DWORD> armedThreadId_{0};
    inline static jmp_buf jmp_{};
    inline static policy::CrashThrottlePolicy throttle_{};
    inline static FaultReport lastFault_;
    inline static std::atomic<bool> hasFaultReport_{false};
};

} // namespace gciv