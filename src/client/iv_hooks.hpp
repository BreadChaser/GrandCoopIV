#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <deque>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include "../shared/log_relay_policy.hpp"
#include <string>
#include <unordered_map>
#include <vector>

#include "../shared/loader_api.hpp"
#include "../shared/remote_roster_policy.hpp"

namespace gciv {

// ---------------------------------------------------------------------------
// Module directory & file logger (writes GrandCoopIV.log next to the ASI)
// ---------------------------------------------------------------------------
class Logger {
public:
    static Logger& Instance() {
        static Logger inst;
        return inst;
    }

#ifndef GCIV_PAYLOAD_DLL
    void Init(HMODULE hMod) {
        std::lock_guard<std::mutex> lk(mu_);
        asiBase_ = reinterpret_cast<uintptr_t>(hMod);
        char path[MAX_PATH] = {};
        if (hMod && GetModuleFileNameA(hMod, path, MAX_PATH) > 0) {
            std::string full(path);
            size_t slash = full.find_last_of("\\/");
            if (slash != std::string::npos) {
                dir_ = full.substr(0, slash + 1);
            }
        }
        if (dir_.empty()) {
            dir_ = ".\\";
        }
        logPath_ = dir_ + "GrandCoopIV.log";
        if (fp_) {
            std::fclose(fp_);
            fp_ = nullptr;
        }
        fp_ = std::fopen(logPath_.c_str(), "w");
        if (fp_) {
            std::fprintf(fp_, "[GrandCoopIV] Log initialized (asiBase=0x%08X)\n",
                         static_cast<uint32_t>(asiBase_));
            std::fflush(fp_);
        }
    }

    uintptr_t GetAsiBase() const { return asiBase_; }

    void Shutdown() {
        std::lock_guard<std::mutex> lk(mu_);
        if (fp_) {
            std::fprintf(fp_, "[GrandCoopIV] Shutdown complete\n");
            std::fflush(fp_);
            std::fclose(fp_);
            fp_ = nullptr;
        }
    }

    void LogLine(const char* msg) {
        if (!msg) return;
        std::lock_guard<std::mutex> lk(mu_);
        if (!fp_) return;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::fprintf(fp_, "[%02u:%02u:%02u.%03u] %s\n",
                     st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);
        std::fflush(fp_);
    }

    void Log(const char* fmt, ...) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!fp_) return;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::fprintf(fp_, "[%02u:%02u:%02u.%03u] ",
                     st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        va_list ap;
        va_start(ap, fmt);
        std::vfprintf(fp_, fmt, ap);
        va_end(ap);
        std::fprintf(fp_, "\n");
        std::fflush(fp_);
    }
#else
    void AttachFromLoader(const LoaderHostApi* api) {
        if (!api) return;
        logFn_ = api->logFn;
        dir_   = api->pluginsDir;
        if (!dir_.empty() && dir_.back() != '\\' && dir_.back() != '/') {
            dir_.push_back('\\');
        }
        if (dir_.empty()) {
            dir_ = ".\\";
        }
    }

    void Shutdown() {}

    void LogLine(const char* msg) {
        if (logFn_ && msg) {
            logFn_(msg);
        }
    }

    void Log(const char* fmt, ...) {
        if (!logFn_ || !fmt) return;
        char buf[1024];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        logFn_(buf);
        if (policy::LogRelayPolicy::ShouldRelay(buf)) {
            std::lock_guard<std::mutex> lk(relayMu_);
            if (relay_.size() < policy::LogRelayPolicy::kMaxQueued) relay_.emplace_back(buf);
        }
    }

    // Takes up to `max` queued lines that should be copied to the server log.
    std::vector<std::string> TakeRelayLines(size_t max) {
        std::lock_guard<std::mutex> lk(relayMu_);
        std::vector<std::string> out;
        while (!relay_.empty() && out.size() < max) {
            out.push_back(std::move(relay_.front()));
            relay_.pop_front();
        }
        return out;
    }

private:
    std::mutex relayMu_;
    std::deque<std::string> relay_;
public:
#endif

    const std::string& GetAsiDir() const { return dir_; }

private:
#ifndef GCIV_PAYLOAD_DLL
    std::mutex mu_;
    std::string logPath_;
    FILE* fp_ = nullptr;
    uintptr_t asiBase_ = 0;
#else
    void (*logFn_)(const char* msg) = nullptr;
#endif
    std::string dir_;
};

#define GCIV_LOG(...) ::gciv::Logger::Instance().Log(__VA_ARGS__)

// ---------------------------------------------------------------------------
// Safe PE pattern scanner across GTAIV.exe sections
// ---------------------------------------------------------------------------
namespace PatternScan {

inline std::vector<uintptr_t> FindAll(HMODULE mod, const char* pattern) {
    std::vector<uintptr_t> results;
    if (!mod || !pattern) return results;

    std::vector<int> bytes;
    const char* p = pattern;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (*p == '?') {
            bytes.push_back(-1);
            ++p;
            if (*p == '?') ++p;
        } else {
            char* end = nullptr;
            unsigned long v = std::strtoul(p, &end, 16);
            if (end == p) break;
            bytes.push_back(static_cast<int>(v & 0xFF));
            p = end;
        }
    }
    if (bytes.empty()) return results;

    auto base = reinterpret_cast<uintptr_t>(mod);
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return results;
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return results;

    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    const size_t patLen = bytes.size();
    const int firstByte = bytes[0];

    for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s) {
        // Scan executable / readable code/data sections
        DWORD chars = sec[s].Characteristics;
        if ((chars & IMAGE_SCN_MEM_READ) == 0 && (chars & IMAGE_SCN_MEM_EXECUTE) == 0)
            continue;
        uintptr_t secStart = base + sec[s].VirtualAddress;
        size_t secSize = sec[s].Misc.VirtualSize;
        if (secSize == 0) secSize = sec[s].SizeOfRawData;
        if (secSize < patLen) continue;

        const uint8_t* mem = reinterpret_cast<const uint8_t*>(secStart);
        const size_t limit = secSize - patLen;
        for (size_t i = 0; i <= limit; ++i) {
            if (firstByte != -1 && mem[i] != static_cast<uint8_t>(firstByte))
                continue;
            bool match = true;
            for (size_t j = 1; j < patLen; ++j) {
                if (bytes[j] != -1 && mem[i + j] != static_cast<uint8_t>(bytes[j])) {
                    match = false;
                    break;
                }
            }
            if (match) {
                results.push_back(secStart + i);
            }
        }
    }
    return results;
}

inline uintptr_t FindFirst(HMODULE mod, const char* pattern, size_t index = 0) {
    auto all = FindAll(mod, pattern);
    if (index < all.size()) return all[index];
    return 0;
}

} // namespace PatternScan

// ---------------------------------------------------------------------------
// GTA IV 1.2.0.59 Pool layout (verified against GTAIV.exe disassembly)
// ---------------------------------------------------------------------------
struct fwBasePool {
    uint8_t* m_aStorage;   // +0x00
    uint8_t* m_aFlags;     // +0x04
    int32_t  m_nCount;     // +0x08 (max slots)
    int32_t  m_nEntrySize; // +0x0C
    int32_t  m_nTop;       // +0x10
    int32_t  m_nUsed;      // +0x14
    uint8_t  m_bAllocated; // +0x18
};

// ---------------------------------------------------------------------------
// Native invocation context (exact RAGE IV layout)
// ---------------------------------------------------------------------------
struct Vec3Native {
    float x;
    float y;
    float z;
};

struct Vec4Native {
    float x;
    float y;
    float z;
    float w;
};

struct scrNativeCallContext {
    void*       m_pReturn;
    uint32_t    m_nArgCount;
    void*       m_pArgs;
    uint32_t    m_nDataCount;
    Vec3Native* m_pOriginalData[4];
    Vec4Native  m_TemporaryData[4];
};

class NativeContext : public scrNativeCallContext {
public:
    static constexpr uint32_t MaxNativeParams = 16;
    static constexpr uint32_t ArgSize = 4;

    uint8_t m_TempStack[MaxNativeParams * ArgSize]{};

    NativeContext() {
        m_pArgs      = m_TempStack;
        m_pReturn    = m_TempStack;
        m_nArgCount  = 0;
        m_nDataCount = 0;
    }

    template <typename T>
    inline void Push(T value) {
        static_assert(sizeof(T) <= ArgSize, "Native argument exceeds 4 bytes");
        if (m_nArgCount >= MaxNativeParams) return;
        uint32_t* slot = reinterpret_cast<uint32_t*>(m_TempStack + ArgSize * m_nArgCount);
        *slot = 0;
        *reinterpret_cast<T*>(slot) = value;
        ++m_nArgCount;
    }

    inline void FinalizeVectors() {
        while (m_nDataCount > 0) {
            --m_nDataCount;
            Vec3Native* orig = m_pOriginalData[m_nDataCount];
            Vec4Native* tmp  = &m_TemporaryData[m_nDataCount];
            if (orig) {
                orig->x = tmp->x;
                orig->y = tmp->y;
                orig->z = tmp->z;
            }
        }
    }

    template <typename T>
    inline T GetResult() {
        FinalizeVectors();
        return *reinterpret_cast<T*>(m_TempStack);
    }
};

// ---------------------------------------------------------------------------
// Global game pointers & CGameProcess hook manager
// ---------------------------------------------------------------------------
class IVHooks {
public:
    using NativeHandler   = void(__cdecl*)(NativeContext*);
    using GetNativeAddrFn = void*(__stdcall*)(uint32_t);
    using GameProcessFn   = void(__cdecl*)();
    using TickCallbackFn  = void(*)();

    static IVHooks& Instance() {
        static IVHooks inst;
        return inst;
    }

    static void Log(const char* fmt, ...) {
        if (!fmt) return;
        char buf[1024];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        Logger::Instance().LogLine(buf);
    }

#ifndef GCIV_PAYLOAD_DLL
    bool ResolvePatterns() {
        HMODULE exe = GetModuleHandleA(nullptr);
        if (!exe) {
            GCIV_LOG("ERROR: GetModuleHandleA(NULL) returned null");
            return false;
        }
        exeBase_ = reinterpret_cast<uintptr_t>(exe);

        // 1. CGameProcess CALL site
        gameProcessCallSite_ = PatternScan::FindFirst(
            exe,
            "E8 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? B9 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? B9");

        // 2. getNativeAddress + NativeTableSize + NativeTablePtr
        // Match index 1 is the script native table on 1.2.0.59; we also keep all candidates
        // so we can verify GET_PLAYER_ID (0x62E319C6) at runtime once the table is populated.
        auto nativeFns = PatternScan::FindAll(exe, "56 8B 35 ? ? ? ? 85 F6 75 06");
        for (uintptr_t addr : nativeFns) {
            nativeFnCandidates_.push_back(reinterpret_cast<GetNativeAddrFn>(addr));
        }
        if (nativeFns.size() >= 2) {
            getNativeAddress_ = reinterpret_cast<GetNativeAddrFn>(nativeFns[1]);
        } else if (!nativeFns.empty()) {
            getNativeAddress_ = reinterpret_cast<GetNativeAddrFn>(nativeFns[0]);
        }

        auto tableSizes = PatternScan::FindAll(
            exe, "8B 35 ? ? ? ? 85 F6 75 06 33 C0 5E C2 04 00 53 57 8B 7C 24 10");
        if (tableSizes.size() >= 2) {
            nativeTableSize_ = *reinterpret_cast<uint32_t**>(tableSizes[1] + 2);
        } else if (!tableSizes.empty()) {
            nativeTableSize_ = *reinterpret_cast<uint32_t**>(tableSizes[0] + 2);
        }

        auto tablePtrs = PatternScan::FindAll(
            exe, "8B 1D ? ? ? ? 8B CF 8B 04 D3 3B C7 74 19 8D 64 24 00 85 C0");
        if (tablePtrs.size() >= 2) {
            nativeTablePtr_ = *reinterpret_cast<uint32_t***>(tablePtrs[1] + 2);
        } else if (!tablePtrs.empty()) {
            nativeTablePtr_ = *reinterpret_cast<uint32_t***>(tablePtrs[0] + 2);
        }

        // 3. Pools
        if (uintptr_t pedPat = PatternScan::FindFirst(exe, "8B 3D ? ? ? ? 8B F1 8B 47")) {
            pPedPool_ = *reinterpret_cast<fwBasePool***>(pedPat + 2);
        }
        if (uintptr_t vehPat = PatternScan::FindFirst(exe, "8B 15 ? ? ? ? 46 3B 72 ? 7C ? 5E")) {
            pVehiclePool_ = *reinterpret_cast<fwBasePool***>(vehPat + 2);
        }

        // 4. Cutscene name, loadscreen flag, current episode
        if (uintptr_t cutPat = PatternScan::FindFirst(
                exe, "68 ? ? ? ? E8 ? ? ? ? 83 C4 ? 85 C0 0F 85 ? ? ? ? F3 0F 10 3D")) {
            pszCurrentCutsceneName_ = *reinterpret_cast<const char**>(cutPat + 1);
        }
        if (uintptr_t loadPat = PatternScan::FindFirst(exe, "80 3D ? ? ? ? ? 53 56 8A FA")) {
            bLoadscreenShown_ = *reinterpret_cast<uint8_t**>(loadPat + 2);
        }
        if (uintptr_t epPat = PatternScan::FindFirst(exe, "83 3D ? ? ? ? ? 75 0F 6A 02")) {
            pCurrentEpisode_ = *reinterpret_cast<int32_t**>(epPat + 2);
        }

        GCIV_LOG("Patterns resolved: exeBase=0x%08X gameProcess=0x%08X getNative=0x%08X "
                 "pedPool=0x%08X vehPool=0x%08X cutscene=0x%08X loadscreen=0x%08X episode=0x%08X",
                 static_cast<uint32_t>(exeBase_),
                 static_cast<uint32_t>(gameProcessCallSite_),
                 reinterpret_cast<uint32_t>(getNativeAddress_),
                 reinterpret_cast<uint32_t>(pPedPool_),
                 reinterpret_cast<uint32_t>(pVehiclePool_),
                 reinterpret_cast<uint32_t>(pszCurrentCutsceneName_),
                 reinterpret_cast<uint32_t>(bLoadscreenShown_),
                 reinterpret_cast<uint32_t>(pCurrentEpisode_));

        return gameProcessCallSite_ != 0 &&
               (getNativeAddress_ != nullptr || (nativeTableSize_ != nullptr && nativeTablePtr_ != nullptr));
    }

    // Chains cleanly with FusionFix (or any other plugin hooking CGameProcess CALL)
    bool InstallGameProcessHook(TickCallbackFn cb) {
        if (!gameProcessCallSite_ || hookInstalled_) return false;
        tickCb_ = cb;

        uint8_t* callSite = reinterpret_cast<uint8_t*>(gameProcessCallSite_);
        if (callSite[0] != 0xE8) {
            GCIV_LOG("ERROR: Expected CALL (0xE8) at 0x%08X, found 0x%02X",
                     static_cast<uint32_t>(gameProcessCallSite_), callSite[0]);
            return false;
        }

        DWORD oldProt = 0;
        if (!VirtualProtect(callSite, 5, PAGE_EXECUTE_READWRITE, &oldProt)) {
            GCIV_LOG("ERROR: VirtualProtect failed on CGameProcess CALL (err=%lu)", GetLastError());
            return false;
        }

        int32_t curRel = *reinterpret_cast<int32_t*>(callSite + 1);
        uintptr_t nextIp = gameProcessCallSite_ + 5;
        origGameProcess_ = reinterpret_cast<GameProcessFn>(nextIp + static_cast<intptr_t>(curRel));
        savedOrigRel32_ = curRel;

        uintptr_t target = reinterpret_cast<uintptr_t>(&GameProcessTrampoline);
        int32_t newRel = static_cast<int32_t>(static_cast<intptr_t>(target) - static_cast<intptr_t>(nextIp));
        *reinterpret_cast<int32_t*>(callSite + 1) = newRel;

        DWORD dummy = 0;
        VirtualProtect(callSite, 5, oldProt, &dummy);
        FlushInstructionCache(GetCurrentProcess(), callSite, 5);

        hookInstalled_ = true;
        GCIV_LOG("Hooked CGameProcess at 0x%08X (chained target=0x%08X -> trampoline=0x%08X)",
                 static_cast<uint32_t>(gameProcessCallSite_),
                 reinterpret_cast<uint32_t>(origGameProcess_),
                 static_cast<uint32_t>(target));
        return true;
    }

    void RemoveGameProcessHook() {
        if (!hookInstalled_ || !gameProcessCallSite_) return;
        uint8_t* callSite = reinterpret_cast<uint8_t*>(gameProcessCallSite_);
        uintptr_t nextIp = gameProcessCallSite_ + 5;
        uintptr_t target = reinterpret_cast<uintptr_t>(&GameProcessTrampoline);
        int32_t expectedRel = static_cast<int32_t>(static_cast<intptr_t>(target) - static_cast<intptr_t>(nextIp));

        // Only restore if nobody else chained on top of us; otherwise just null tickCb_
        tickCb_ = nullptr;
        if (callSite[0] == 0xE8 && *reinterpret_cast<int32_t*>(callSite + 1) == expectedRel) {
            DWORD oldProt = 0;
            if (VirtualProtect(callSite, 5, PAGE_EXECUTE_READWRITE, &oldProt)) {
                *reinterpret_cast<int32_t*>(callSite + 1) = savedOrigRel32_;
                DWORD dummy = 0;
                VirtualProtect(callSite, 5, oldProt, &dummy);
                FlushInstructionCache(GetCurrentProcess(), callSite, 5);
            }
        }
        hookInstalled_ = false;
    }

    void InstallCrashLogger() {
        prevCrashFilter_ = SetUnhandledExceptionFilter(&CrashFilterProc);
    }

    void RemoveCrashLogger() {
        if (prevCrashFilter_) {
            SetUnhandledExceptionFilter(prevCrashFilter_);
            prevCrashFilter_ = nullptr;
        }
    }

    void SetPayloadBase(uintptr_t base) { payloadBase_ = base; }

    void PopulateLoaderHostApi(LoaderHostApi& api) {
        EnsureNativeFnVerified();
        api.abiVersion          = LOADER_ABI_VERSION;
        api.structSize          = static_cast<uint32_t>(sizeof(LoaderHostApi));
        api.exeBase             = exeBase_;
        api.getNativeAddrFn     = reinterpret_cast<void*>(getNativeAddress_);
        api.nativeTableSizePtr  = nativeTableSize_;
        api.nativeTablePtr      = nativeTablePtr_;
        api.pedPoolPtrPtr       = reinterpret_cast<void*>(pPedPool_);
        api.vehPoolPtrPtr       = reinterpret_cast<void*>(pVehiclePool_);
        api.currentCutsceneName = pszCurrentCutsceneName_;
        api.loadscreenShownPtr  = bLoadscreenShown_;
        api.currentEpisodePtr   = pCurrentEpisode_;
    }

    bool IsHookInstalled() const { return hookInstalled_; }
#else
    // Payload mode: attaches to pre-resolved addresses owned by GrandCoopIV.asi.
    // Installs zero hooks, zero threads, and zero exception filters.
    bool AttachFromLoader(const LoaderHostApi* api) {
        if (!api) return false;
        if (api->abiVersion != LOADER_ABI_VERSION || api->structSize < sizeof(LoaderHostApi)) {
            return false;
        }
        Logger::Instance().AttachFromLoader(api);
        exeBase_                = api->exeBase;
        getNativeAddress_       = reinterpret_cast<GetNativeAddrFn>(api->getNativeAddrFn);
        nativeFnVerified_       = (getNativeAddress_ != nullptr);
        nativeTableSize_        = api->nativeTableSizePtr;
        nativeTablePtr_         = api->nativeTablePtr;
        pPedPool_               = reinterpret_cast<fwBasePool**>(api->pedPoolPtrPtr);
        pVehiclePool_           = reinterpret_cast<fwBasePool**>(api->vehPoolPtrPtr);
        pszCurrentCutsceneName_ = api->currentCutsceneName;
        bLoadscreenShown_       = api->loadscreenShownPtr;
        pCurrentEpisode_        = api->currentEpisodePtr;
        setLastNativeHashFn_    = api->setLastNativeHashFn;
        setTickPhaseFn_         = api->setTickPhaseFn;
        handlerCache_.clear();
        return getNativeAddress_ != nullptr || (nativeTableSize_ != nullptr && nativeTablePtr_ != nullptr);
    }
#endif

    NativeHandler GetNativeHandler(uint32_t hash) {
        if (hash == 0) return nullptr;

        auto it = handlerCache_.find(hash);
        if (it != handlerCache_.end()) {
            return it->second;
        }

#ifndef GCIV_PAYLOAD_DLL
        EnsureNativeFnVerified();
#endif

        NativeHandler fn = nullptr;
        if (getNativeAddress_) {
            fn = reinterpret_cast<NativeHandler>(getNativeAddress_(hash));
        }
        if (!fn && nativeTableSize_ && nativeTablePtr_) {
            uint32_t tableSize = *nativeTableSize_;
            uint32_t* table = *nativeTablePtr_;
            uint32_t tableSizeAfter = *nativeTableSize_;
            if (tableSize > 0 && tableSizeAfter == tableSize && table != nullptr) {
                uint32_t idx = hash % tableSize;
                uint32_t tmp = hash;
                uint32_t cur = table[2 * idx];
                uint32_t probes = 0;
                while (cur != hash && cur != 0 && probes < tableSize) {
                    tmp = (tmp >> 1) + 1;
                    idx = (tmp + idx) % tableSize;
                    cur = table[2 * idx];
                    ++probes;
                }
                if (cur == hash) {
                    fn = reinterpret_cast<NativeHandler>(table[2 * idx + 1]);
                }
            }
        }

        if (fn) {
            handlerCache_.emplace(hash, fn);
        }
        return fn;
    }

    // Locate the live native hash table slot (&table[2*idx + 1]) for a given native hash.
    // Returns nullptr if the table pointer is unavailable or the hash is not present.
    uint32_t* FindNativeTableSlot(uint32_t hash) {
        if (hash == 0 || !nativeTableSize_ || !nativeTablePtr_) return nullptr;
        uint32_t tableSize = *nativeTableSize_;
        uint32_t* table = *nativeTablePtr_;
        uint32_t tableSizeAfter = *nativeTableSize_;
        if (tableSize == 0 || tableSizeAfter != tableSize || !table) return nullptr;

        uint32_t idx = hash % tableSize;
        uint32_t tmp = hash;
        uint32_t cur = table[2 * idx];
        uint32_t probes = 0;
        while (cur != hash && cur != 0 && probes < tableSize) {
            tmp = (tmp >> 1) + 1;
            idx = (tmp + idx) % tableSize;
            cur = table[2 * idx];
            ++probes;
        }
        return (cur == hash) ? &table[2 * idx + 1] : nullptr;
    }

    void CacheNativeHandler(uint32_t hash, NativeHandler fn) {
        if (hash != 0 && fn != nullptr) {
            handlerCache_[hash] = fn;
        }
    }

    template <typename R, typename... Args>
    inline R InvokeNative(uint32_t hash, Args... args) {
        NativeContext ctx;
        (ctx.Push(args), ...);

        SetLastNativeHash(hash);
        NativeHandler fn = GetNativeHandler(hash);
        if (fn) {
            fn(&ctx);
        } else if constexpr (!std::is_void_v<R>) {
            return R{};
        } else {
            return;
        }

        if constexpr (!std::is_void_v<R>) {
            return ctx.GetResult<R>();
        } else {
            ctx.FinalizeVectors();
        }
    }

    void SetLastNativeHash(uint32_t hash) {
        lastNativeHash_ = hash;
#ifdef GCIV_PAYLOAD_DLL
        if (setLastNativeHashFn_) setLastNativeHashFn_(hash);
#endif
    }
    uint32_t GetLastNativeHash() const { return lastNativeHash_; }
    uintptr_t GetExeBase() const { return exeBase_; }
    void SetTickPhase(const char* phase) {
        tickPhase_ = phase;
#ifdef GCIV_PAYLOAD_DLL
        if (setTickPhaseFn_) setTickPhaseFn_(phase);
#endif
    }
    const char* GetTickPhase() const { return tickPhase_ ? tickPhase_ : "none"; }

    bool IsLoadscreenShown() const {
        if (!bLoadscreenShown_) return false;
        return (*bLoadscreenShown_) != 0;
    }

    int32_t GetCurrentEpisodeMemory(int32_t unknown = 0) const {
        if (!pCurrentEpisode_) return unknown;
        int32_t ep = *pCurrentEpisode_;
        return (ep >= 0 && ep <= 2) ? ep : unknown;
    }

    std::string GetCurrentCutsceneName() const {
        if (!pszCurrentCutsceneName_) return {};
        // Safely check first byte and cap length at 47
        if (pszCurrentCutsceneName_[0] == '\0') return {};
        char buf[48] = {};
        for (int i = 0; i < 47; ++i) {
            char c = pszCurrentCutsceneName_[i];
            if (c == '\0') break;
            if (c < 0x20 || c > 0x7E) return {};
            buf[i] = c;
        }
        return std::string(buf);
    }

    // Raw pool enumeration: caller filters with DOES_CHAR_EXIST / DOES_VEHICLE_EXIST
    void EnumeratePoolHandles(fwBasePool** ppPool, std::vector<int32_t>& outHandles) const {
        outHandles.clear();
        if (!ppPool) return;
        fwBasePool* pool = *ppPool;
        if (!pool || reinterpret_cast<uintptr_t>(pool) < 0x10000u) return;
        if (reinterpret_cast<uintptr_t>(pool->m_aFlags) < 0x10000u) return;
        if (pool->m_bAllocated == 0) return;
        if (pool->m_nCount <= 0 || pool->m_nCount > 4096) return;

        int32_t reserveCount = std::min<int32_t>(pool->m_nUsed > 0 ? pool->m_nUsed : 64, pool->m_nCount);
        outHandles.reserve(static_cast<size_t>(reserveCount));
        for (int32_t i = 0; i < pool->m_nCount; ++i) {
            uint8_t flag = pool->m_aFlags[i];
            if ((flag & 0x80u) == 0u) {
                int32_t handle = static_cast<int32_t>(flag) + (i << 8);
                if (handle != 0) {
                    outHandles.push_back(handle);
                }
            }
        }
    }

    void GetRawPedHandles(std::vector<int32_t>& out) const {
        EnumeratePoolHandles(pPedPool_, out);
    }

    void GetRawVehicleHandles(std::vector<int32_t>& out) const {
        EnumeratePoolHandles(pVehiclePool_, out);
    }

    // Bounds-checked pool handle verification: rejects negative/corrupted handles such as
    // 0xFEE13299 returned by GTA IV's buggy GET_CHAR_IN_CAR_PASSENGER_SEAT on empty seats.
    bool IsPoolHandleValid(fwBasePool** ppPool, int32_t handle) const {
        if (handle <= 0) return false;
        if (!ppPool) return true; // fallback to native if pool pointer unavailable
        fwBasePool* pool = *ppPool;
        if (!pool || reinterpret_cast<uintptr_t>(pool) < 0x10000u) return false;
        if (pool->m_bAllocated == 0) return false;
        if (!policy::LocalGameplaySafetyPolicy::IsPoolHandleInBounds(handle, pool->m_nCount)) return false;
        if (reinterpret_cast<uintptr_t>(pool->m_aFlags) < 0x10000u) return false;
        const int32_t idx = handle >> 8;
        return policy::LocalGameplaySafetyPolicy::PoolHandleGenerationMatches(handle, pool->m_aFlags[idx]);
    }

    size_t PedPoolUsed() const {
        const auto* pool = pPedPool_ ? *pPedPool_ : nullptr;
        return pool && pool->m_nUsed > 0 && pool->m_nUsed <= 4096 ? static_cast<size_t>(pool->m_nUsed) : 0u;
    }

    bool IsValidPedHandle(int32_t handle) const {
        return IsPoolHandleValid(pPedPool_, handle);
    }

    bool IsValidVehicleHandle(int32_t handle) const {
        return IsPoolHandleValid(pVehiclePool_, handle);
    }

    const uint8_t* PedAddress(int32_t handle) const { return EntityAddress(pPedPool_, handle); }
    // Null also when a vehicle is smaller than the caller needs.
    const uint8_t* VehicleAddress(int32_t handle, size_t needed = 0) const {
        const uint8_t* at = EntityAddress(pVehiclePool_, handle);
        return at && static_cast<size_t>((*pVehiclePool_)->m_nEntrySize) >= needed ? at : nullptr;
    }

    const uint8_t* EntityAddress(fwBasePool** ppPool, int32_t handle) const {
        if (!ppPool || !*ppPool || !IsPoolHandleValid(ppPool, handle)) return nullptr;
        const auto* pool = *ppPool;
        if (reinterpret_cast<uintptr_t>(pool->m_aStorage) < 0x10000u ||
            pool->m_nEntrySize < 0x200 || pool->m_nEntrySize > 0x4000) return nullptr;
        return pool->m_aStorage + static_cast<size_t>(handle >> 8) * pool->m_nEntrySize;
    }

    // Returns true ONLY for pure ambient population peds (m_nCreatedBy == 1).
    // Protects all story/mission/script-owned peds (m_nCreatedBy == 2) from Clean World pruning.
    bool IsPedAmbient(int32_t handle) const {
        if (!pPedPool_ || handle <= 0) return false;
        fwBasePool* pool = *pPedPool_;
        if (!pool || reinterpret_cast<uintptr_t>(pool) < 0x10000u) return false;
        if (pool->m_bAllocated == 0) return false;
        if (pool->m_nCount <= 0 || pool->m_nCount > 4096) return false;
        if (pool->m_nEntrySize < 0xA64 || pool->m_nEntrySize > 0x4000) return false;
        if (reinterpret_cast<uintptr_t>(pool->m_aStorage) < 0x10000u) return false;
        if (reinterpret_cast<uintptr_t>(pool->m_aFlags) < 0x10000u) return false;
        int32_t idx = handle >> 8;
        if (idx < 0 || idx >= pool->m_nCount) return false;
        uint8_t flag = pool->m_aFlags[idx];
        if ((flag & 0x80u) != 0u || flag != static_cast<uint8_t>(handle & 0xFF)) return false;
        const uint8_t* pedObj = pool->m_aStorage + static_cast<size_t>(idx) * static_cast<size_t>(pool->m_nEntrySize);
        return pedObj[0xA60] == 1;
    }

    // Clears CEntity::m_nFlags bit 0x8 (bFixedWaitingForCollision, offset +0x24 verified in 1.2.0.59)
    // so FreezeCarPosition/FreezeCharPosition(false) can call ActivateObject (0x00B230B0) even if
    // GTA IV's 256-slot CScriptEntities wait table (0x012BD0C4) was saturated before a hot-reload.
    bool ClearEntityWaitingForCollision(fwBasePool** ppPool, int32_t handle) const {
        if (!ppPool || handle <= 0) return false;
        fwBasePool* pool = *ppPool;
        if (!pool || reinterpret_cast<uintptr_t>(pool) < 0x10000u) return false;
        if (pool->m_bAllocated == 0) return false;
        if (pool->m_nCount <= 0 || pool->m_nCount > 4096) return false;
        if (pool->m_nEntrySize < 0x40 || pool->m_nEntrySize > 0x4000) return false;
        if (reinterpret_cast<uintptr_t>(pool->m_aStorage) < 0x10000u) return false;
        if (reinterpret_cast<uintptr_t>(pool->m_aFlags) < 0x10000u) return false;
        int32_t idx = handle >> 8;
        if (idx < 0 || idx >= pool->m_nCount) return false;
        uint8_t flag = pool->m_aFlags[idx];
        if ((flag & 0x80u) != 0u || flag != static_cast<uint8_t>(handle & 0xFF)) return false;
        uint8_t* entObj = pool->m_aStorage + static_cast<size_t>(idx) * static_cast<size_t>(pool->m_nEntrySize);
        uint32_t* pFlags = reinterpret_cast<uint32_t*>(entObj + 0x24);
        if ((*pFlags & 0x8u) != 0u) {
            *pFlags &= ~0x8u;
            return true;
        }
        return false;
    }

    bool ClearVehicleWaitingForCollision(int32_t vehHandle) const {
        return ClearEntityWaitingForCollision(pVehiclePool_, vehHandle);
    }

    bool ClearPedWaitingForCollision(int32_t pedHandle) const {
        return ClearEntityWaitingForCollision(pPedPool_, pedHandle);
    }

private:
#ifndef GCIV_PAYLOAD_DLL
    void EnsureNativeFnVerified() {
        if (!nativeFnVerified_ && !nativeFnCandidates_.empty()) {
            static constexpr uint32_t kGetPlayerIdHash = 0x62E319C6u;
            for (auto fn : nativeFnCandidates_) {
                if (fn && fn(kGetPlayerIdHash) != nullptr) {
                    getNativeAddress_ = fn;
                    nativeFnVerified_ = true;
                    break;
                }
            }
        }
    }

    // Raw words from the top of the stack: return addresses name the caller, the rest its objects.
    static void LogCrashStack(uintptr_t esp) {
        uint32_t words[64]{};
        SIZE_T got = 0;
        // Unlike a plain read this cannot fault inside the crash handler.
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(esp), words, sizeof(words), &got);
        for (size_t i = 0; i + 8 <= got / 4; i += 8) {
            const uint32_t* w = words + i;
            GCIV_LOG("CRASH STACK: %08X %08X %08X %08X %08X %08X %08X %08X", w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
        }
    }

    static LONG WINAPI CrashFilterProc(EXCEPTION_POINTERS* ep) {
        auto& self = Instance();
        if (ep && ep->ExceptionRecord) {
            uintptr_t addr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
            GCIV_LOG("CRASH: code=0x%08X addr=0x%08X (exeBase=0x%08X asiBase=0x%08X payloadBase=0x%08X) phase='%s' lastNative=0x%08X",
                     static_cast<uint32_t>(ep->ExceptionRecord->ExceptionCode),
                     static_cast<uint32_t>(addr),
                     static_cast<uint32_t>(self.exeBase_),
                     static_cast<uint32_t>(Logger::Instance().GetAsiBase()),
                     static_cast<uint32_t>(self.payloadBase_),
                     self.GetTickPhase(),
                     self.lastNativeHash_);
            if (ep->ContextRecord) {
                GCIV_LOG("CRASH REGS: EAX=0x%08X EBX=0x%08X ECX=0x%08X EDX=0x%08X ESI=0x%08X EDI=0x%08X ESP=0x%08X EBP=0x%08X",
                         static_cast<uint32_t>(ep->ContextRecord->Eax),
                         static_cast<uint32_t>(ep->ContextRecord->Ebx),
                         static_cast<uint32_t>(ep->ContextRecord->Ecx),
                         static_cast<uint32_t>(ep->ContextRecord->Edx),
                         static_cast<uint32_t>(ep->ContextRecord->Esi),
                         static_cast<uint32_t>(ep->ContextRecord->Edi),
                         static_cast<uint32_t>(ep->ContextRecord->Esp),
                         static_cast<uint32_t>(ep->ContextRecord->Ebp));
                LogCrashStack(static_cast<uintptr_t>(ep->ContextRecord->Esp));
            }
        }
        if (self.prevCrashFilter_) {
            return self.prevCrashFilter_(ep);
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }

    static void __cdecl GameProcessTrampoline() {
        auto& self = Instance();
        if (self.origGameProcess_) {
            self.origGameProcess_();
        }
        if (self.tickCb_) {
            self.tickCb_();
        }
    }

    uintptr_t       gameProcessCallSite_    = 0;
    int32_t         savedOrigRel32_         = 0;
    GameProcessFn   origGameProcess_        = nullptr;
    TickCallbackFn  tickCb_                 = nullptr;
    bool            hookInstalled_          = false;
    uintptr_t       payloadBase_            = 0;
    LPTOP_LEVEL_EXCEPTION_FILTER prevCrashFilter_ = nullptr;
    std::vector<GetNativeAddrFn> nativeFnCandidates_;
#else
    void (*setLastNativeHashFn_)(uint32_t hash) = nullptr;
    void (*setTickPhaseFn_)(const char* phase)  = nullptr;
#endif

    uintptr_t       exeBase_                = 0;
    uint32_t        lastNativeHash_         = 0;
    const char*     tickPhase_              = "init";

    GetNativeAddrFn getNativeAddress_       = nullptr;
    bool            nativeFnVerified_       = false;
    uint32_t*       nativeTableSize_        = nullptr;
    uint32_t**      nativeTablePtr_         = nullptr;

    fwBasePool**    pPedPool_               = nullptr;
    fwBasePool**    pVehiclePool_           = nullptr;
    const char*     pszCurrentCutsceneName_ = nullptr;
    uint8_t*        bLoadscreenShown_       = nullptr;
    int32_t*        pCurrentEpisode_        = nullptr;

    std::unordered_map<uint32_t, NativeHandler> handlerCache_;
};

} // namespace gciv
