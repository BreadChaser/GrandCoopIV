#pragma once

#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "../shared/reload_policy.hpp"

namespace gciv::reload {

// Optional ASI export. Only fixed-size values cross the DLL boundary. Keep
// V1 stable and never retain the ASI's pointer outside Shutdown / Init.
struct Avatar {
    uint32_t id = 0;
    iv::Ped ped = 0;
    iv::Blip blip = 0;
    uintptr_t address = 0;
    uint32_t model = 0;
    bool collisionPinned = false;
    bool fallback = false;

    bool Valid() const {
        if (!address || !model || model == iv::Models::PLAYER_NIKO || ped == iv::GetLocalPlayerPed() ||
            address != reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(ped)) ||
            !iv::DoesCharExist(ped)) return false;
        uint32_t actual = 0;
        iv::GetCharModel(ped, &actual);
        return actual == model;
    }

    void Release() {
        if (iv::DoesBlipExist(blip)) iv::RemoveBlip(blip);
        if (Valid()) {
            if (collisionPinned) iv::SetLoadCollisionForCharFlag(ped, false);
            iv::DeleteChar(&ped);
        }
        *this = {};
    }
};

struct Handoff {
    uint32_t playerId = 0;
    uint32_t helloSeq = 0;
    uint32_t savedMs = 0;
    Avatar avatars[32]{};
    Interiors interiors{};

    void Clear() {
        for (auto& a : avatars) if (a.id) a.Release();
        if (!interiors.host) {
            for (uint32_t i = 0; i < interiors.count; ++i) iv::RemoveIpl(interiors.names[i]);
        }
        interiors.count = 0;
        playerId = 0;
    }
};

#ifdef GCIV_PAYLOAD_DLL
using Access = Handoff* (*)();
inline Access LoaderAccess() {
    auto loader = GetModuleHandleW(L"GrandCoopIV.asi");
    return loader ? reinterpret_cast<Access>(reinterpret_cast<void*>(
        GetProcAddress(loader, "GCIV_ReloadHandoffV1"))) : nullptr;
}

// Older ASIs can still resume the session. They cannot reclaim detached
// characters if loading the replacement fails, so transfer no handles.
inline bool SaveLegacy(const Handoff& h) {
    char data[80]{};
    std::snprintf(data, sizeof(data), "%lu %u %u %u", GetCurrentProcessId(), h.savedMs, h.playerId, h.helloSeq);
    return SetEnvironmentVariableA("GCIV_RELOAD_SESSION", data) != 0;
}

inline void Take(Handoff& h) {
    if (auto access = LoaderAccess()) {
        if (auto* source = access()) {
            h = *source;
            *source = {};
        }
        return;
    }
    char data[80]{};
    DWORD n = GetEnvironmentVariableA("GCIV_RELOAD_SESSION", data, sizeof(data));
    SetEnvironmentVariableA("GCIV_RELOAD_SESSION", nullptr);
    unsigned long pid = 0;
    if (!n || n >= sizeof(data) ||
        std::sscanf(data, "%lu %u %u %u", &pid, &h.savedMs, &h.playerId, &h.helloSeq) != 4 ||
        pid != GetCurrentProcessId() || GetTickCount() - h.savedMs >= GraceMs) h = {};
}
#else
inline Handoff* current = nullptr;
extern "C" __declspec(dllexport) inline Handoff* GCIV_ReloadHandoffV1() { return current; }

struct SwapScope {
    Handoff data;
    explicit SwapScope(bool active) { if (active) current = &data; }
    ~SwapScope() {
        current = nullptr;
        data.Clear(); // failed load/init or a legacy replacement
    }
};
#endif

} // namespace gciv::reload
