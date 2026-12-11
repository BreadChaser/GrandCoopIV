#pragma once
#include <cstdint>
#include "protocol.hpp"

namespace gciv {

// Versioned C ABI bridge passed from permanent GrandCoopIV.asi loader
// into hot-reloadable GrandCoopIV.Client.dll payload.
struct LoaderHostApi {
    uint32_t abiVersion; // LOADER_ABI_VERSION
    uint32_t structSize; // sizeof(LoaderHostApi)

    // Resolved GTA IV 1.2.0.59 engine addresses (owned permanently by loader)
    uintptr_t exeBase;
    void*     getNativeAddrFn;       // void* (__stdcall*)(uint32_t)
    uint32_t* nativeTableSizePtr;
    uint32_t** nativeTablePtr;
    void*     pedPoolPtrPtr;         // fwBasePool**
    void*     vehPoolPtrPtr;         // fwBasePool**
    const char* currentCutsceneName;
    uint8_t*  loadscreenShownPtr;
    int32_t*  currentEpisodePtr;

    // Loader paths & connection target
    char pluginsDir[260];
    char iniPath[260];
    char serverIp[64];
    uint16_t serverPort;
    uint8_t  autoConnectNow; // 1 = connect immediately on init
    uint8_t  reserved;
    char username[32];
    uint64_t loadedPayloadHash;

    // Loader callbacks (valid for lifetime of GrandCoopIV.asi)
    void (*logFn)(const char* msg);
    void (*requestHotReloadFn)(uint64_t expectedHash, const char* reason);
    void (*openLoaderConnectMenuFn)();
    void (*setLastNativeHashFn)(uint32_t hash);
    void (*setTickPhaseFn)(const char* phase);
};

// Exported C entry points implemented by GrandCoopIV.Client.dll
using PayloadInitFn     = bool (*)(const LoaderHostApi* api);
using PayloadTickFn     = void (*)();
using PayloadShutdownFn = void (*)();
using PayloadIsConnectedFn = bool (*)();
using PayloadIsMenuOpenFn  = bool (*)();
using PayloadCanHotSwapFn  = bool (*)();

} // namespace gciv
