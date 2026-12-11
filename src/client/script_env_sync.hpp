#pragma once

#include "conversation_sync.hpp"
#include "deep_telemetry.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "script_obj_pickup_sync.hpp"
#include "../shared/protocol.hpp"
#include "../shared/cutscene_policy.hpp"
#include "../shared/sync_policies.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace gciv {

// Clean-room native-table hook for story script environment natives on Host:
//   - REQUEST_IPL (0x59FD4E83) / REMOVE_IPL (0x787F38B5)
//   - SET_CUTSCENE_EXTRA_ROOM_POS (0x226A7227)
//   - LOAD_SCENE (0x39F62BFB) / START_LOAD_SCENE (0x54320B58)
//   - LOAD_SCENE_FOR_ROOM_BY_KEY (0x6E904C1A)
// Captures every mission-script IPL and cutscene room/scene load into a fixed
// ring buffer (zero heap allocs inside native hooks), drains it on Host's tick,
// and relays reliably to Partners over existing CoopCmdKind::NotifyToast ("@SYS:...").
class ScriptEnvSync {
public:
    static ScriptEnvSync& Instance() {
        static ScriptEnvSync inst;
        return inst;
    }

    enum class EvKind : uint8_t {
        None = 0,
        IplAdd,
        IplRemove,
        ExtraRoomPos,
        LoadScene,
        StartLoadScene,
        LoadRoomByKey,
        AdditionalText,
        PrintNow,
        PrintHelp,
        DoorState,
        BuildingSwap,
        ScriptFire,
        PrintBig,
        PrintBigQ,
        PrintQueued,
        ClearPrints,
        ObjCreate,
        ObjDelete,
        PickupCreate,
        PickupRemove,
    };

    struct QueuedEvent {
        EvKind   kind = EvKind::None;
        char     name[56]{};
        char     name2[40]{};
        float    x = 0.0f, y = 0.0f, z = 0.0f, f = 0.0f;
        uint32_t a = 0, b = 0;
    };

    bool Install() {
        if (installed_) return true;
        auto& hooks = IVHooks::Instance();

        // Prime IVHooks's handler cache BEFORE swapping native table slots so our
        // own iv::* calls always invoke the original game handlers directly with zero recursion.
        // Note: We intentionally do NOT hook LOAD_SCENE / START_LOAD_SCENE so hospital
        // respawns and engine streaming paths stay 100% untouched.
        InstallOne(0,  0x59FD4E83u, &HookRequestIpl);
        InstallOne(1,  0x787F38B5u, &HookRemoveIpl);
        InstallOne(2,  0x226A7227u, &HookSetCutsceneExtraRoomPos);
        InstallOne(3,  0x6E904C1Au, &HookLoadSceneForRoomByKey);
        InstallOne(4,  0x6A9F01AFu, &HookRequestAdditionalText);
        InstallOne(5,  0x73B01573u, &HookPrintNow);
        InstallOne(6,  0x71076BBAu, &HookPrintHelp);
        // Slots 7-13 & 15 (conversation/phone natives) intentionally not hooked:
        // ConversationSync polls g_ScriptedConversation directly so pre-loaded
        // .sco scripts (spcellphone.sco, main.sco) are captured 100% reliably.
        InstallOne(14, 0x10974B70u, &HookSetStateOfClosestDoorOfType);
        InstallOne(16, 0x5E077484u, &HookSwapNearestBuildingModel);
        InstallOne(17, 0x24742BB9u, &HookStartScriptFire);
        InstallOne(18, 0x2C8A5404u, &HookPrintBig);
        InstallOne(19, 0x2B2E39BBu, &HookPrintBigQ);
        InstallOne(20, 0x0A491CFFu, &HookPrint);
        InstallOne(21, 0x1D8C324Au, &HookClearPrints);
        InstallOne(22, 0x4DE152A0u, &HookCreateObject);
        InstallOne(23, 0x75C51A26u, &HookCreateObjectNoOffset);
        InstallOne(24, 0x62FE6290u, &HookDeleteObject);
        InstallOne(25, 0x7E2868D4u, &HookCreatePickup);
        InstallOne(26, 0x2119007Fu, &HookRemovePickup);
        InstallOne(kCharInCarSlot, 0x7D037B40u, &HookIsCharInCar);

        LocateCutsceneSkipPatchSite();
        LocateFindBuildingFn();

        int ok = 0;
        for (int i = 0; i < kNumHooks; ++i) {
            if (slots_[i].stub != nullptr) ++ok;
        }
        installed_ = (ok > 0);
        (void)hooks;
        GCIV_LOG("ScriptEnvSync: Installed %d/%d reload-safe native hooks (skipPatch=%d)",
                 ok, kActiveHooks, skipPatchAddr_ ? 1 : 0);
        return ok > 0;
    }

    // Toggle GTA IV's native cutscene-skip branch (exeBase+0x5C6A86: 74 11 <-> EB 11).
    // Blocks Partner from accidentally skipping cutscenes and blocks Backspace/Space/Enter
    // inside F10 Bug Reports from skipping cutscenes for both Host and Partner.
    void SetCutsceneSkipBlocked(bool blocked) {
        if (!skipPatchAddr_) LocateCutsceneSkipPatchSite();
        if (!skipPatchAddr_ || skipBlocked_ == blocked) return;
        DWORD oldProt = 0;
        if (VirtualProtect(skipPatchAddr_, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
            *skipPatchAddr_ = blocked ? static_cast<uint8_t>(0xEB) : static_cast<uint8_t>(0x74);
            FlushInstructionCache(GetCurrentProcess(), skipPatchAddr_, 1);
            VirtualProtect(skipPatchAddr_, 1, oldProt, &oldProt);
            skipBlocked_ = blocked;
        }
    }

    void Uninstall() {
        SetCutsceneSkipBlocked(false);
        if (!installed_) return;
        for (int i = 0; i < kNumHooks; ++i) {
            if (slots_[i].stub) {
                // Atomically clear detour pointer while KEEPING the persistent VirtualAlloc
                // trampoline live! Any running .sco script that cached the native pointer in
                // scrProgram->m_pNatives[] will cleanly tail-jump straight to origHandler
                // across DLL unloads and hot-reloads with zero dangling pointers.
                InterlockedExchange(reinterpret_cast<volatile LONG*>(&slots_[i].stub->detourFn), 0);
            }
            slots_[i].stub = nullptr;
            slots_[i].orig = nullptr;
        }
        installed_ = false;
        GCIV_LOG("ScriptEnvSync: Persistent hook trampolines disarmed cleanly");
    }

    void UninstallSilent() {
        SetCutsceneSkipBlocked(false);
        for (int i = 0; i < kNumHooks; ++i) {
            if (slots_[i].stub) {
                InterlockedExchange(reinterpret_cast<volatile LONG*>(&slots_[i].stub->detourFn), 0);
            }
            slots_[i].stub = nullptr;
            slots_[i].orig = nullptr;
        }
        installed_ = false;
    }

    void ResetSession(bool deferPartnerIplRemoval) {
        qHead_.store(0);
        qTail_.store(0);
        activeHostIpls_.clear();
        activeHostGxts_.clear();
        activeHostDoors_.clear();
        activeHostSwaps_.clear();
        partnerSwaps_.clear();
        pendingPartnerSwapLogs_.clear();
        objPickup_.Reset();
        convSync_.Reset();
        lastRelayedCash_    = -1;
        lastCashPollMs_     = 0;
        lastGxtPollMs_      = 0;
        lastLandmarkPollMs_ = 0;
        lastPartnerSwapMs_  = 0;
        lastFirePollMs_     = 0;
        lastFireRelayMs_ = 0;
        lastHostFireCount_ = 0;
        lastPrintKey_.clear();
        lastHelpKey_.clear();
        lastBigKey_.clear();
        lastBigMs_ = 0;
        hasExtraRoom_ = false;
        extraRoomScene_.clear();
        partnerHasExtraRoom_ = false;
        if (deferPartnerIplRemoval) {
            pendingPartnerIplRemovals_.insert(partnerLoadedIpls_.begin(), partnerLoadedIpls_.end());
            return;
        }
        // Clean up any IPLs we loaded on Partner so we leave the world clean on disconnect
        pendingPartnerIplRemovals_.clear();
        for (const auto& name : partnerLoadedIpls_) {
            if (!name.empty()) iv::RemoveIpl(name.c_str());
        }
        partnerLoadedIpls_.clear();
    }

    void SetCaptureEnabled(bool enabled) {
        captureEnabled_.store(enabled);
    }

    void OnConversationAuthority(const NetClient& net, uint32_t nowMs) {
        convSync_.OnAuthority(net, nowMs);
    }

    void OnConversationFragment(const CoopCmdPayload& cmd, uint32_t sender, uint32_t sequence,
                                const NetClient& net, uint32_t nowMs) {
        convSync_.Receive(cmd, sender, sequence, net, nowMs);
    }

    // Drain captured Host script events and relay to all Partners reliably
    void TickHost(uint32_t nowMs, NetClient& net, float lx, float ly, float lz) {
        if (!installed_) Install();
        captureEnabled_.store(true);
        QueuedEvent ev{};
        while (PopEvent(ev)) {
            switch (ev.kind) {
                case EvKind::IplAdd: {
                    if (ev.name[0] == '\0') break;
                    std::string n(ev.name);
                    if (activeHostIpls_.insert(n).second) {
                        GCIV_LOG("ScriptEnvSync: Host script REQUEST_IPL('%s') -> relaying", n.c_str());
                        SendSysCmd(net, 0, ("IPL+:" + n).c_str(), lx, ly, lz, 0, 0);
                        telem::EmitEvent(net, lx, ly, lz, "SCR_IPL+ %s", n.c_str());
                    }
                    break;
                }
                case EvKind::IplRemove: {
                    if (ev.name[0] == '\0') break;
                    std::string n(ev.name);
                    if (activeHostIpls_.erase(n) > 0) {
                        GCIV_LOG("ScriptEnvSync: Host script REMOVE_IPL('%s') -> relaying", n.c_str());
                        SendSysCmd(net, 0, ("IPL-:" + n).c_str(), lx, ly, lz, 0, 0);
                        telem::EmitEvent(net, lx, ly, lz, "SCR_IPL- %s", n.c_str());
                    }
                    break;
                }
                case EvKind::ExtraRoomPos: {
                    hasExtraRoom_ = true;
                    extraRoomScene_.clear();
                    extraRoomX_ = ev.x; extraRoomY_ = ev.y; extraRoomZ_ = ev.z;
                    GCIV_LOG("ScriptEnvSync: Host script SET_CUTSCENE_EXTRA_ROOM_POS(%.1f,%.1f,%.1f) -> relaying",
                             ev.x, ev.y, ev.z);
                    SendSysCmd(net, 0, "XRM", ev.x, ev.y, ev.z, 0, 0);
                    telem::EmitEvent(net, ev.x, ev.y, ev.z, "SCR_XRM");
                    break;
                }
                case EvKind::LoadScene:
                case EvKind::StartLoadScene: {
                    float dx = ev.x - lastRelayedLscX_;
                    float dy = ev.y - lastRelayedLscY_;
                    float dz = ev.z - lastRelayedLscZ_;
                    float d2 = dx * dx + dy * dy + dz * dz;
                    if (d2 > 225.0f || (nowMs - lastRelayedLscMs_ >= 1500)) {
                        lastRelayedLscX_ = ev.x; lastRelayedLscY_ = ev.y; lastRelayedLscZ_ = ev.z;
                        lastRelayedLscMs_ = nowMs;
                        GCIV_LOG("ScriptEnvSync: Host script %s(%.1f,%.1f,%.1f)",
                                 ev.kind == EvKind::LoadScene ? "LOAD_SCENE" : "START_LOAD_SCENE",
                                 ev.x, ev.y, ev.z);
                        SendSysCmd(net, 0, "LSC", ev.x, ev.y, ev.z,
                                   ev.kind == EvKind::LoadScene ? 1 : 0, 0);
                        telem::EmitEvent(net, ev.x, ev.y, ev.z, "SCR_LSC");
                    }
                    break;
                }
                case EvKind::LoadRoomByKey: {
                    GCIV_LOG("ScriptEnvSync: Host script LOAD_SCENE_FOR_ROOM_BY_KEY(intr=%u, key=0x%08X)",
                             ev.a, ev.b);
                    char buf[48];
                    std::snprintf(buf, sizeof(buf), "LRM:%u:%X", ev.a, ev.b);
                    SendSysCmd(net, 0, buf, lx, ly, lz, 0, ev.a);
                    telem::EmitEvent(net, lx, ly, lz, "SCR_LRM %u %X", ev.a, ev.b);
                    break;
                }
                case EvKind::AdditionalText: {
                    if (ev.name[0] == '\0' || ev.a > 16u) break;
                    std::string n(ev.name);
                    auto it = activeHostGxts_.find(ev.a);
                    if (it == activeHostGxts_.end() || it->second != n) {
                        activeHostGxts_[ev.a] = n;
                        char buf[56];
                        std::snprintf(buf, sizeof(buf), "GXT:%u:%s", ev.a, n.c_str());
                        SendSysCmd(net, 0, buf, lx, ly, lz, 0, ev.a);
                        GCIV_LOG("ScriptEnvSync: Host REQUEST_ADDITIONAL_TEXT('%s', slot=%u) -> relaying",
                                 n.c_str(), ev.a);
                        telem::EmitEvent(net, lx, ly, lz, "SCR_GXT %u %s", ev.a, n.c_str());
                    }
                    break;
                }
                case EvKind::PrintNow: {
                    if (ev.name[0] == '\0') break;
                    std::string key(ev.name);
                    uint32_t dur = (ev.a >= 500u && ev.a <= 30000u) ? ev.a : 5000u;
                    if (key != lastPrintKey_ || (nowMs - lastPrintMs_ >= 2500)) {
                        lastPrintKey_ = key;
                        lastPrintMs_  = nowMs;
                        char buf[56];
                        std::snprintf(buf, sizeof(buf), "PRT:%u:%s", dur, key.c_str());
                        SendSysCmd(net, 0, buf, lx, ly, lz, 0, dur);
                    }
                    break;
                }
                case EvKind::PrintHelp: {
                    if (ev.name[0] == '\0') break;
                    std::string key(ev.name);
                    if (key != lastHelpKey_ || (nowMs - lastHelpMs_ >= 5000)) {
                        lastHelpKey_ = key;
                        lastHelpMs_  = nowMs;
                        char buf[56];
                        std::snprintf(buf, sizeof(buf), "HLP:%s", key.c_str());
                        SendSysCmd(net, 0, buf, lx, ly, lz, 0, 0);
                    }
                    break;
                }
                case EvKind::DoorState: {
                    if (ev.a == 0) break;
                    int qx = static_cast<int>(std::round(ev.x * 0.5f));
                    int qy = static_cast<int>(std::round(ev.y * 0.5f));
                    uint64_t key = (static_cast<uint64_t>(ev.a) << 32) ^
                                   (static_cast<uint64_t>(static_cast<uint32_t>(qx) & 0xFFFFu) << 16) ^
                                   static_cast<uint64_t>(static_cast<uint32_t>(qy) & 0xFFFFu);
                    DoorRecord rec{ ev.a, ev.x, ev.y, ev.z, ev.b != 0, ev.f };
                    auto it = activeHostDoors_.find(key);
                    if (it == activeHostDoors_.end() || it->second.locked != rec.locked ||
                        std::fabs(it->second.heading - rec.heading) > 0.05f) {
                        if (activeHostDoors_.size() < 96u || it != activeHostDoors_.end()) {
                            activeHostDoors_[key] = rec;
                        }
                        char buf[48];
                        int hInt = static_cast<int>(std::round(rec.heading * 100.0f));
                        std::snprintf(buf, sizeof(buf), "DR:%X:%u:%d", rec.modelHash, rec.locked ? 1u : 0u, hInt);
                        SendSysCmd(net, 0, buf, rec.x, rec.y, rec.z, rec.locked ? 1 : 0, rec.modelHash);
                    }
                    break;
                }
                case EvKind::BuildingSwap: {
                    if (ev.a == 0 || ev.b == 0) break;
                    uint64_t key = (static_cast<uint64_t>(ev.a) << 32) | static_cast<uint64_t>(ev.b);
                    SwapRecord rec{ ev.x, ev.y, ev.z, ev.f, ev.a, ev.b };
                    if (activeHostSwaps_.size() < 32u || activeHostSwaps_.count(key)) {
                        activeHostSwaps_[key] = rec;
                    }
                    char buf[52];
                    int rInt = static_cast<int>(std::round(rec.radius));
                    std::snprintf(buf, sizeof(buf), "BS:%X:%X:%d", rec.fromModel, rec.toModel, rInt);
                    SendSysCmd(net, 0, buf, rec.x, rec.y, rec.z, 0, rec.fromModel);
                    GCIV_LOG("ScriptEnvSync: Host SWAP_NEAREST_BUILDING_MODEL(0x%X -> 0x%X r=%.0f) -> relaying",
                             rec.fromModel, rec.toModel, rec.radius);
                    break;
                }
                case EvKind::ScriptFire: {
                    if (nowMs - lastFireRelayMs_ >= 600u) {
                        lastFireRelayMs_ = nowMs;
                        char buf[32];
                        int maxC = std::max(0, std::min(25, static_cast<int>(ev.a)));
                        int gas  = (ev.b != 0) ? 1 : 0;
                        std::snprintf(buf, sizeof(buf), "FIRE:%d:%d", maxC, gas);
                        SendSysCmd(net, 0, buf, ev.x, ev.y, ev.z, 0, 0);
                    }
                    break;
                }
                case EvKind::PrintBig:
                case EvKind::PrintBigQ: {
                    if (ev.name[0] == '\0') break;
                    std::string key(ev.name);
                    uint32_t dur = (ev.a >= 500u && ev.a <= 20000u) ? ev.a : 4000u;
                    uint32_t sty = (ev.b <= 10u) ? ev.b : 1u;
                    if (key != lastBigKey_ || (nowMs - lastBigMs_ >= 2000u)) {
                        lastBigKey_ = key;
                        lastBigMs_  = nowMs;
                        char buf[56];
                        const char* pfx = (ev.kind == EvKind::PrintBigQ) ? "BIGQ" : "BIG";
                        std::snprintf(buf, sizeof(buf), "%s:%u:%u:%.34s", pfx, dur, sty, key.c_str());
                        SendSysCmd(net, 0, buf, lx, ly, lz, 0, dur);
                    }
                    break;
                }
                case EvKind::PrintQueued: {
                    if (ev.name[0] == '\0') break;
                    std::string key(ev.name);
                    uint32_t dur = (ev.a >= 500u && ev.a <= 30000u) ? ev.a : 5000u;
                    if (key != lastPrintKey_ || (nowMs - lastPrintMs_ >= 2500u)) {
                        lastPrintKey_ = key;
                        lastPrintMs_  = nowMs;
                        char buf[56];
                        std::snprintf(buf, sizeof(buf), "PRQ:%u:%.42s", dur, key.c_str());
                        SendSysCmd(net, 0, buf, lx, ly, lz, 0, dur);
                    }
                    break;
                }
                case EvKind::ClearPrints: {
                    SendSysCmd(net, 0, "CLRP", lx, ly, lz, 0, 0);
                    break;
                }
                case EvKind::ObjCreate: {
                    objPickup_.OnHostObjCreate(net, ev.a, ev.b, ev.x, ev.y, ev.z,
                                               ev.f > 0.5f, lx, ly, lz);
                    break;
                }
                case EvKind::ObjDelete: {
                    objPickup_.OnHostObjDelete(net, ev.b, lx, ly, lz);
                    break;
                }
                case EvKind::PickupCreate: {
                    objPickup_.OnHostPickupCreate(net, ev.a, ev.b, ev.x, ev.y, ev.z,
                                                  static_cast<uint32_t>(ev.f), lx, ly, lz);
                    break;
                }
                case EvKind::PickupRemove: {
                    objPickup_.OnHostPickupRemove(net, ev.b, lx, ly, lz);
                    break;
                }
                default:
                    break;
            }
        }

        // Poll tracked Host mission objects/pickups every 650ms for movement/deletion/collection
        objPickup_.PollHostObjects(nowMs, net, lx, ly, lz);
        objPickup_.PollHostPickups(nowMs, net, lx, ly, lz);

        // Directly poll GTA IV's live CText additional-GXT slot table (exeBase + 0xD6BFF0) every
        // 400ms so Partner ALWAYS loads active mission/cutscene subtitle & dialogue GXT tables
        // even when a pre-loaded script bypassed our REQUEST_ADDITIONAL_TEXT hook!
        PollHostLoadedGxts(nowMs, net, lx, ly, lz, false);

        // Directly poll g_ScriptedConversation (exeBase + 0xE84A60) every Host tick so 100% of
        // phone calls (spcellphone.sco) & in-world conversations relay atomically with zero reordering.
        convSync_.PollHost(nowMs, net, lx, ly, lz, [&]() {
            PollHostLoadedGxts(nowMs, net, lx, ly, lz, true);
        });

        // Probe story-progression landmark buildings (Roman's cab depot & Hove Beach apartment)
        // whenever Host is close enough for their interiors to be streamed in.
        PollHostLandmarkBuildings(nowMs, net, lx, ly, lz);

        // Poll Host cash every 2s and sync changes to all Partners cleanly
        if (net.IsConnected() && (lastCashPollMs_ == 0 || (nowMs - lastCashPollMs_) >= 2000u)) {
            lastCashPollMs_ = nowMs;
            int32_t cash = 0;
            iv::StoreScore(iv::GetPlayerId(), &cash);
            if (cash != lastRelayedCash_) {
                lastRelayedCash_ = cash;
                char buf[32];
                std::snprintf(buf, sizeof(buf), "CASH:%d", cash);
                SendSysCmd(net, 0, buf, lx, ly, lz, 0, 0);
            }
        }

        // Detect Molotov / world fires around Host (even when not started via START_SCRIPT_FIRE)
        if (net.IsConnected() && (lastFirePollMs_ == 0 || (nowMs - lastFirePollMs_) >= 1200u)) {
            lastFirePollMs_ = nowMs;
            uint32_t cnt = iv::GetNumberOfFiresInRange(lx, ly, lz, 35.0f);
            if (cnt > 0u && (lastHostFireCount_ == 0u || cnt >= lastHostFireCount_ + 2u) &&
                (lastFireRelayMs_ == 0u || (nowMs - lastFireRelayMs_) >= 3500u)) {
                // Coarse 2-ring probe to locate fire cluster near Host
                float bestX = lx, bestY = ly, bestZ = lz;
                uint32_t bestN = iv::GetNumberOfFiresInRange(lx, ly, lz, 6.0f);
                static constexpr float kDirs[8][2] = {
                    {1,0}, {0.707f,0.707f}, {0,1}, {-0.707f,0.707f},
                    {-1,0}, {-0.707f,-0.707f}, {0,-1}, {0.707f,-0.707f}
                };
                for (float r : { 10.0f, 22.0f }) {
                    for (int i = 0; i < 8; ++i) {
                        float px = lx + kDirs[i][0] * r;
                        float py = ly + kDirs[i][1] * r;
                        uint32_t n = iv::GetNumberOfFiresInRange(px, py, lz, 7.5f);
                        if (n > bestN) {
                            bestN = n;
                            bestX = px; bestY = py; bestZ = lz;
                        }
                    }
                }
                if (bestN > 0u) {
                    float gz = bestZ;
                    if (iv::GetGroundZFor3dCoord(bestX, bestY, bestZ + 3.0f, &gz)) bestZ = gz;
                    lastFireRelayMs_ = nowMs;
                    SendSysCmd(net, 0, "FIRE:4:0", bestX, bestY, bestZ, 0, 0);
                }
            }
            lastHostFireCount_ = cnt;
        }
    }

    // Replay all active IPLs, GXT tables, doors, cash & extra room pos to a newly joined Partner
    void ReplayToPartners(NetClient& net, uint32_t targetPlayerId = 0) {
        PollHostLoadedGxts(GetTickCount(), net, 0.0f, 0.0f, 0.0f, true);
        for (const auto& n : activeHostIpls_) {
            SendSysCmd(net, targetPlayerId, ("IPL+:" + n).c_str(), 0, 0, 0, 0, 0);
        }
        for (const auto& kv : activeHostGxts_) {
            char buf[56];
            std::snprintf(buf, sizeof(buf), "GXT:%u:%s", kv.first, kv.second.c_str());
            SendSysCmd(net, targetPlayerId, buf, 0, 0, 0, 0, kv.first);
        }
        for (const auto& kv : activeHostDoors_) {
            const auto& rec = kv.second;
            char buf[48];
            int hInt = static_cast<int>(std::round(rec.heading * 100.0f));
            std::snprintf(buf, sizeof(buf), "DR:%X:%u:%d", rec.modelHash, rec.locked ? 1u : 0u, hInt);
            SendSysCmd(net, targetPlayerId, buf, rec.x, rec.y, rec.z, rec.locked ? 1 : 0, rec.modelHash);
        }
        for (const auto& kv : activeHostSwaps_) {
            const auto& rec = kv.second;
            char buf[52];
            int rInt = static_cast<int>(std::round(rec.radius));
            std::snprintf(buf, sizeof(buf), "BS:%X:%X:%d", rec.fromModel, rec.toModel, rInt);
            SendSysCmd(net, targetPlayerId, buf, rec.x, rec.y, rec.z, 0, rec.fromModel);
        }
        objPickup_.ReplayToPartners(net, targetPlayerId);
        // Probe Host's Roman Cab Depot (+ LOD) & Hove Beach Apartment intact/burnt state
        // using verified brook_s.wpl coords & models so joining Partners match Host immediately!
        for (const auto& lm : kLandmarks_) {
            uint32_t intactH = iv::Joaat(lm.intactName);
            uint32_t burntH  = iv::Joaat(lm.burntName);
            uint64_t kIntact = (static_cast<uint64_t>(burntH) << 32) | static_cast<uint64_t>(intactH);
            uint64_t kBurnt  = (static_cast<uint64_t>(intactH) << 32) | static_cast<uint64_t>(burntH);
            if (activeHostSwaps_.count(kIntact) || activeHostSwaps_.count(kBurnt)) continue;
            bool hostIntact = false;
            bool hostBurnt  = false;
            if (findBuildingFn_) {
                hostIntact = HasBuildingModelNear(lm.x, lm.y, lm.z, 75.0f, intactH);
                hostBurnt  = HasBuildingModelNear(lm.x, lm.y, lm.z, 75.0f, burntH);
            }
            if (!hostIntact && !hostBurnt) {
                uint32_t intr = 0;
                iv::GetInteriorAtCoords(lm.intrX, lm.intrY, lm.intrZ, &intr);
                if (intr != 0) hostIntact = true;
            }
            if (!hostIntact && !hostBurnt) continue;
            uint32_t fromM = hostIntact ? burntH  : intactH;
            uint32_t toM   = hostIntact ? intactH : burntH;
            char buf[52];
            std::snprintf(buf, sizeof(buf), "BS:%X:%X:75", fromM, toM);
            SendSysCmd(net, targetPlayerId, buf, lm.x, lm.y, lm.z, 0, fromM);
        }
        int32_t cash = 0;
        iv::StoreScore(iv::GetPlayerId(), &cash);
        lastRelayedCash_ = cash;
        {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "CASH:%d", cash);
            SendSysCmd(net, targetPlayerId, buf, 0, 0, 0, 0, 0);
        }
        if (hasExtraRoom_) {
            SendSysCmd(net, targetPlayerId, "XRM", extraRoomX_, extraRoomY_, extraRoomZ_, 0, 0);
        }
    }

    // Apply relayed @SYS:* command on Partner
    void ApplyOnPartner(const char* cmdStr, const CoopCmdPayload& cmd, bool partnerInCutscene) {
        if (!cmdStr || !cmdStr[0]) return;
        const uint32_t nowMs = GetTickCount();
        if (objPickup_.ApplyPartner(cmdStr, cmd)) return;
        if (std::strncmp(cmdStr, "IPL+:", 5) == 0) {
            const char* name = cmdStr + 5;
            if (name[0] != '\0') {
                pendingPartnerIplRemovals_.erase(name);
                partnerLoadedIpls_.insert(name);
                iv::RequestIpl(name);
                GCIV_LOG("ScriptEnvSync: Partner applied REQUEST_IPL('%s')", name);
            }
            return;
        }
        if (std::strncmp(cmdStr, "IPL-:", 5) == 0) {
            const char* name = cmdStr + 5;
            if (name[0] != '\0') {
                if (partnerInCutscene) {
                    // CRITICAL: Never unload an IPL (like Shipintro) while Partner is still
                    // finishing the cutscene a few seconds behind Host — defer until Stage 8!
                    pendingPartnerIplRemovals_.insert(name);
                    GCIV_LOG("ScriptEnvSync: Deferred REMOVE_IPL('%s') until Partner cutscene finishes", name);
                } else {
                    partnerLoadedIpls_.erase(name);
                    iv::RemoveIpl(name);
                    GCIV_LOG("ScriptEnvSync: Partner applied REMOVE_IPL('%s')", name);
                }
            }
            return;
        }
        if (std::strcmp(cmdStr, "XRM") == 0) {
            if (!policy::WireSanitizer::IsValidWorldPos(cmd.x, cmd.y, cmd.z)) return;
            partnerHasExtraRoom_ = true;
            partnerExtraX_ = cmd.x; partnerExtraY_ = cmd.y; partnerExtraZ_ = cmd.z;
            GCIV_LOG("ScriptEnvSync: Cached Partner cutscene room (%.1f,%.1f,%.1f)",
                     cmd.x, cmd.y, cmd.z);
            return;
        }
        if (std::strcmp(cmdStr, "LSC") == 0) {
            if (!policy::WireSanitizer::IsValidWorldPos(cmd.x, cmd.y, cmd.z)) return;
            // Never call StartLoadScene while Partner is actively watching a cutscene (causes audio desync/stutter)
            if (!partnerInCutscene && (std::fabs(cmd.x) > 1.0f || std::fabs(cmd.y) > 1.0f)) {
                iv::RequestCollisionAtPosn(cmd.x, cmd.y, cmd.z);
                uint32_t intr = 0;
                iv::GetInteriorAtCoords(cmd.x, cmd.y, cmd.z, &intr);
                if (intr != 0) iv::ActivateInterior(intr, true);
                iv::StartLoadScene(cmd.x, cmd.y, cmd.z);
            }
            return;
        }
        if (std::strncmp(cmdStr, "LRM:", 4) == 0) {
            unsigned intr = 0, rkey = 0;
            if (std::sscanf(cmdStr + 4, "%u:%X", &intr, &rkey) == 2 && intr != 0) {
                iv::ActivateInterior(intr, true);
                iv::LoadSceneForRoomByKey(intr, rkey);
                GCIV_LOG("ScriptEnvSync: Partner applied LOAD_SCENE_FOR_ROOM_BY_KEY(%u, 0x%X)", intr, rkey);
            }
            return;
        }
        if (std::strncmp(cmdStr, "GXT:", 4) == 0) {
            unsigned slot = 0;
            char name[48] = {};
            if (std::sscanf(cmdStr + 4, "%u:%47s", &slot, name) == 2 && name[0] != '\0' && slot <= 16u) {
                iv::RequestAdditionalText(name, slot);
                convSync_.OnPartnerGxtRequested(slot, name, nowMs);
                GCIV_LOG("ScriptEnvSync: Partner applied REQUEST_ADDITIONAL_TEXT('%s', slot=%u)", name, slot);
            }
            return;
        }
        if (std::strncmp(cmdStr, "PRT:", 4) == 0) {
            unsigned dur = 0;
            char key[48] = {};
            if (std::sscanf(cmdStr + 4, "%u:%47s", &dur, key) == 2 && key[0] != '\0') {
                if (dur < 500u || dur > 30000u) dur = 5000u;
                iv::PrintNow(key, dur, true);
            }
            return;
        }
        if (std::strncmp(cmdStr, "HLP:", 4) == 0) {
            const char* key = cmdStr + 4;
            if (key[0] != '\0') {
                iv::PrintHelp(key);
            }
            return;
        }
        if (std::strcmp(cmdStr, "HEAL") == 0) {
            iv::Ped me = iv::GetLocalPlayerPed();
            if (iv::DoesCharExist(me) && !iv::IsCharDead(me)) {
                iv::SetCharHealth(me, 200);
                uint32_t arm = 0;
                iv::GetCharArmour(me, &arm);
                if (arm < 100u) iv::AddArmourToChar(me, 100u - arm);
            }
            return;
        }
        if (std::strncmp(cmdStr, "CASH:", 5) == 0) {
            int32_t hostCash = std::atoi(cmdStr + 5);
            if (hostCash >= 0) {
                iv::Player pid = iv::GetPlayerId();
                int32_t curCash = 0;
                iv::StoreScore(pid, &curCash);
                if (curCash != hostCash) {
                    iv::AddScore(pid, hostCash - curCash);
                }
            }
            return;
        }
        if (std::strncmp(cmdStr, "DR:", 3) == 0) {
            if (!policy::WireSanitizer::IsValidWorldPos(cmd.x, cmd.y, cmd.z)) return;
            unsigned model = 0, locked = 0;
            int hInt = 0;
            if (std::sscanf(cmdStr + 3, "%X:%u:%d", &model, &locked, &hInt) >= 2 && model != 0) {
                iv::SetStateOfClosestDoorOfType(model, cmd.x, cmd.y, cmd.z, locked != 0,
                                                static_cast<float>(hInt) * 0.01f);
            }
            return;
        }
        if (std::strncmp(cmdStr, "BS:", 3) == 0) {
            if (!policy::WireSanitizer::IsValidWorldPos(cmd.x, cmd.y, cmd.z)) return;
            unsigned fromM = 0, toM = 0;
            int rInt = 60;
            if (std::sscanf(cmdStr + 3, "%X:%X:%d", &fromM, &toM, &rInt) >= 2 && fromM != 0 && toM != 0) {
                // Guard against pre-hotfix server-cached landmark replays that had Cab Depot / Apt swapped
                if ((fromM == 0x22CFD47Au && toM == 0x508968BBu && cmd.y < -400.0f) ||
                    (fromM == 0x0ABF4FAFu && toM == 0xB073342Cu && cmd.y > -400.0f)) {
                    return;
                }
                float rad = (rInt >= 5 && rInt <= 500) ? static_cast<float>(rInt) : 60.0f;
                uint64_t key = (static_cast<uint64_t>(fromM) << 32) | static_cast<uint64_t>(toM);
                uint64_t revKey = (static_cast<uint64_t>(toM) << 32) | static_cast<uint64_t>(fromM);
                partnerSwaps_.erase(revKey);
                if (partnerSwaps_.size() < 32u || partnerSwaps_.count(key)) {
                    partnerSwaps_[key] = SwapRecord{ cmd.x, cmd.y, cmd.z, rad, fromM, toM };
                }
                bool hadFrom = HasBuildingModelNear(cmd.x, cmd.y, cmd.z, rad, fromM);
                iv::SwapNearestBuildingModel(cmd.x, cmd.y, cmd.z, rad, fromM, toM);
                bool hasTo = HasBuildingModelNear(cmd.x, cmd.y, cmd.z, rad, toM);
                // When restoring an intact landmark (Cab Depot / Apartment), also re-activate its interior
                if (toM == 0x508968BBu || toM == 0xB073342Cu) {
                    uint32_t intr = 0;
                    iv::GetInteriorAtCoords(cmd.x, cmd.y, cmd.z, &intr);
                    if (intr != 0) iv::ActivateInterior(intr, true);
                }
                GCIV_LOG("ScriptEnvSync: Partner applied SWAP_NEAREST_BUILDING_MODEL(0x%X -> 0x%X r=%.0f hadFrom=%d hasTo=%d)",
                         fromM, toM, rad, hadFrom ? 1 : 0, hasTo ? 1 : 0);
                if (pendingPartnerSwapLogs_.size() < 32u) {
                    pendingPartnerSwapLogs_.push_back(SwapLogEntry{
                        fromM, toM, hadFrom, hasTo, cmd.x, cmd.y, cmd.z
                    });
                }
            }
            return;
        }
        if (std::strncmp(cmdStr, "FIRE:", 5) == 0) {
            if (!policy::WireSanitizer::IsValidWorldPos(cmd.x, cmd.y, cmd.z)) return;
            if (partnerInCutscene) return;
            int maxC = 4, gas = 0;
            std::sscanf(cmdStr + 5, "%d:%d", &maxC, &gas);
            maxC = std::max(0, std::min(15, maxC));
            if (iv::GetNumberOfFiresInRange(cmd.x, cmd.y, cmd.z, 5.0f) == 0u) {
                iv::StartScriptFire(cmd.x, cmd.y, cmd.z, maxC, gas ? 1 : 0);
            }
            return;
        }
        if (std::strncmp(cmdStr, "BIG:", 4) == 0 || std::strncmp(cmdStr, "BIGQ:", 5) == 0) {
            bool queued = (cmdStr[3] == 'Q');
            const char* p = cmdStr + (queued ? 5 : 4);
            unsigned dur = 4000, sty = 1;
            char key[44] = {};
            if (std::sscanf(p, "%u:%u:%43s", &dur, &sty, key) == 3 && key[0] != '\0') {
                if (dur < 500u || dur > 20000u) dur = 4000u;
                if (sty > 10u) sty = 1u;
                if (queued) iv::PrintBigQ(key, dur, sty);
                else        iv::PrintBig(key, dur, sty);
            }
            return;
        }
        if (std::strncmp(cmdStr, "PRQ:", 4) == 0) {
            unsigned dur = 5000;
            char key[48] = {};
            if (std::sscanf(cmdStr + 4, "%u:%47s", &dur, key) == 2 && key[0] != '\0') {
                if (dur < 500u || dur > 30000u) dur = 5000u;
                iv::Print(key, dur, true);
            }
            return;
        }
        if (std::strcmp(cmdStr, "CLRP") == 0) {
            if (!convSync_.ShouldSuppressClearPrints(nowMs)) {
                iv::ClearPrints();
            }
            return;
        }
        if (std::strncmp(cmdStr, "OBJ+:", 5) == 0) {
            return;
        }
        if (std::strncmp(cmdStr, "OBJM:", 5) == 0) {
            return;
        }
        if (std::strncmp(cmdStr, "OBJ-:", 5) == 0) {
            return;
        }
    }

    // Non-blocking Partner mission object/pickup model streaming & spawning + proximity building swaps
    void TickPartner(uint32_t nowMs, float lx, float ly, float lz, bool partnerInCutscene, NetClient* net = nullptr) {
        objPickup_.TickPartner(nowMs, lx, ly, lz, partnerInCutscene);
        convSync_.TickPartner(nowMs, lx, ly, lz, partnerInCutscene, net);
        if (!pendingPartnerSwapLogs_.empty() && net && net->IsConnected()) {
            for (const auto& lg : pendingPartnerSwapLogs_) {
                telem::EmitEvent(*net, lg.x, lg.y, lg.z,
                                 "SCR_BS %X->%X from=%d to=%d",
                                 lg.fromM, lg.toM,
                                 lg.hadFrom ? 1 : 0, lg.hasTo ? 1 : 0);
            }
            pendingPartnerSwapLogs_.clear();
        }
        if (!partnerInCutscene && !partnerSwaps_.empty() &&
            (lastPartnerSwapMs_ == 0 || (nowMs - lastPartnerSwapMs_) >= 2000u)) {
            lastPartnerSwapMs_ = nowMs;
            for (const auto& kv : partnerSwaps_) {
                const SwapRecord& rec = kv.second;
                float dx = rec.x - lx, dy = rec.y - ly, dz = rec.z - lz;
                if ((dx * dx + dy * dy + dz * dz) <= 240.0f * 240.0f) {
                    bool hadFrom = HasBuildingModelNear(rec.x, rec.y, rec.z, rec.radius, rec.fromModel);
                    iv::SwapNearestBuildingModel(rec.x, rec.y, rec.z, rec.radius, rec.fromModel, rec.toModel);
                    if (hadFrom && net && net->IsConnected()) {
                        bool hasTo = HasBuildingModelNear(rec.x, rec.y, rec.z, rec.radius, rec.toModel);
                        if (rec.toModel == 0x508968BBu || rec.toModel == 0xB073342Cu) {
                            uint32_t intr = 0;
                            iv::GetInteriorAtCoords(rec.x, rec.y, rec.z, &intr);
                            if (intr != 0) iv::ActivateInterior(intr, true);
                        }
                        telem::EmitEvent(*net, rec.x, rec.y, rec.z,
                                         "SCR_BS_RE %X->%X to=%d",
                                         rec.fromModel, rec.toModel, hasTo ? 1 : 0);
                    }
                }
            }
        }
    }

    void FlushDeferredPartnerIplRemovals() {
        if (pendingPartnerIplRemovals_.empty()) return;
        for (const auto& name : pendingPartnerIplRemovals_) {
            if (!name.empty()) {
                partnerLoadedIpls_.erase(name);
                iv::RemoveIpl(name.c_str());
                GCIV_LOG("ScriptEnvSync: Flushed deferred REMOVE_IPL('%s') after cutscene", name.c_str());
            }
        }
        pendingPartnerIplRemovals_.clear();
    }

    void BindHostExtraRoomToCutscene(const std::string& name) {
        if (!hasExtraRoom_) return;
        if (!extraRoomScene_.empty() && extraRoomScene_ != name) {
            hasExtraRoom_ = false;
            extraRoomScene_.clear();
            return;
        }
        extraRoomScene_ = name;
    }

    void EndHostCutsceneExtraRoom(const std::string& name) {
        if (extraRoomScene_ != name) return;
        hasExtraRoom_ = false;
        extraRoomScene_.clear();
    }

    bool TakePartnerExtraRoomNear(float& x, float& y, float& z) {
        if (!partnerHasExtraRoom_) return false;
        partnerHasExtraRoom_ = false;
        if (!policy::CutsceneRoomPolicy::IsNearScene(x, y, z, partnerExtraX_, partnerExtraY_, partnerExtraZ_)) {
            return false;
        }
        x = partnerExtraX_; y = partnerExtraY_; z = partnerExtraZ_;
        return true;
    }

private:
    static constexpr int kCharInCarSlot = 27;
    static constexpr int kNumHooks    = 28;
    static constexpr int kActiveHooks = 20;
    static constexpr uint32_t kQueueCap = 128;

    struct DoorRecord {
        uint32_t modelHash = 0;
        float    x = 0.0f, y = 0.0f, z = 0.0f;
        bool     locked = false;
        float    heading = 0.0f;
    };

    struct SwapRecord {
        float    x = 0.0f, y = 0.0f, z = 0.0f;
        float    radius    = 60.0f;
        uint32_t fromModel = 0;
        uint32_t toModel   = 0;
    };

    static constexpr uint32_t kStubMagic   = 0x56494347u; // "GCIV"
    static constexpr uint32_t kStubVersion = 1u;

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

    static PersistentHookStub* TryReuseExistingStub(uint32_t curAddr) {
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

    static PersistentHookStub* AllocPersistentStub(uint32_t origHandler, uint32_t detourFn) {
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

    void LocateCutsceneSkipPatchSite() {
        if (skipPatchAddr_) return;
        HMODULE exe = GetModuleHandleA(nullptr);
        if (!exe) return;
        auto* p = reinterpret_cast<uint8_t*>(exe) + 0x5C6A84u;
        if (p[0] == 0x84 && p[1] == 0xC0 &&
            (p[2] == 0x74 || p[2] == 0xEB) && p[3] == 0x11 &&
            p[4] == 0x6A && p[5] == 0x00 && p[6] == 0xC6 && p[7] == 0x05) {
            skipPatchAddr_ = p + 2;
            skipBlocked_   = (p[2] == 0xEB);
        }
    }

    void InstallOne(int idx, uint32_t hash, IVHooks::NativeHandler detour) {
        auto& hooks = IVHooks::Instance();
        uint32_t* slot = hooks.FindNativeTableSlot(hash);
        if (!slot || *slot == 0) return;

        PersistentHookStub* stub = TryReuseExistingStub(*slot);
        if (stub) {
            auto orig = reinterpret_cast<IVHooks::NativeHandler>(stub->origHandler);
            hooks.CacheNativeHandler(hash, orig);
            slots_[idx].stub = stub;
            slots_[idx].orig = orig;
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
        slots_[idx].stub = stub;
        slots_[idx].orig = orig;
        *slot = reinterpret_cast<uint32_t>(stub->code);
    }

    // Fast portable readable-memory probe for pointers captured outside
    // TickCrashGuard (mission .sco native hooks). Rejects user-space-invalid
    // ranges and verifies the whole requested span is committed and readable.
    static bool IsReadableMemory(const void* ptr, size_t minBytes) {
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

    static void CopySafeStr(char* dst, size_t dstSize, const char* src) {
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

    void PushEvent(const QueuedEvent& ev) {
        uint32_t head = qHead_.load(std::memory_order_relaxed);
        uint32_t next = (head + 1) % kQueueCap;
        if (next == qTail_.load(std::memory_order_acquire)) return;
        queue_[head] = ev;
        qHead_.store(next, std::memory_order_release);
    }

    bool PopEvent(QueuedEvent& out) {
        uint32_t tail = qTail_.load(std::memory_order_relaxed);
        if (tail == qHead_.load(std::memory_order_acquire)) return false;
        out = queue_[tail];
        qTail_.store((tail + 1) % kQueueCap, std::memory_order_release);
        return true;
    }

    static void SendSysCmd(NetClient& net, uint32_t targetId, const char* body,
                           float x, float y, float z, uint8_t flag, uint32_t netId) {
        if (!net.IsConnected()) return;
        CoopCmdPayload cmd{};
        cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        cmd.targetPlayerId = targetId;
        cmd.x = x; cmd.y = y; cmd.z = z;
        cmd.flag = flag;
        cmd.netId = netId;
        std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:%s", body);
        net.SendReliable(MsgType::CoopCmd, cmd);
    }

    static void __cdecl HookRequestIpl(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 1) {
            const char* s = *reinterpret_cast<const char* const*>(ctx->m_pArgs);
            QueuedEvent ev{};
            ev.kind = EvKind::IplAdd;
            CopySafeStr(ev.name, sizeof(ev.name), s);
            if (ev.name[0] != '\0') self.PushEvent(ev);
        }
        if (self.slots_[0].orig) self.slots_[0].orig(ctx);
    }

    static void __cdecl HookRemoveIpl(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 1) {
            const char* s = *reinterpret_cast<const char* const*>(ctx->m_pArgs);
            QueuedEvent ev{};
            ev.kind = EvKind::IplRemove;
            CopySafeStr(ev.name, sizeof(ev.name), s);
            if (ev.name[0] != '\0') self.PushEvent(ev);
        }
        if (self.slots_[1].orig) self.slots_[1].orig(ctx);
    }

    static void __cdecl HookSetCutsceneExtraRoomPos(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 3) {
            const float* a = reinterpret_cast<const float*>(ctx->m_pArgs);
            QueuedEvent ev{};
            ev.kind = EvKind::ExtraRoomPos;
            ev.x = a[0]; ev.y = a[1]; ev.z = a[2];
            self.PushEvent(ev);
        }
        if (self.slots_[2].orig) self.slots_[2].orig(ctx);
    }

    static void __cdecl HookLoadSceneForRoomByKey(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 2) {
            const uint32_t* a = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            QueuedEvent ev{};
            ev.kind = EvKind::LoadRoomByKey;
            ev.a = a[0]; ev.b = a[1];
            self.PushEvent(ev);
        }
        if (self.slots_[3].orig) self.slots_[3].orig(ctx);
    }

    static void __cdecl HookRequestAdditionalText(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 2) {
            const uint32_t* a = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            const char* s = reinterpret_cast<const char*>(static_cast<uintptr_t>(a[0]));
            QueuedEvent ev{};
            ev.kind = EvKind::AdditionalText;
            CopySafeStr(ev.name, sizeof(ev.name), s);
            ev.a = a[1];
            if (ev.name[0] != '\0') self.PushEvent(ev);
        }
        if (self.slots_[4].orig) self.slots_[4].orig(ctx);
    }

    static void __cdecl HookPrintNow(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 2) {
            const uint32_t* a = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            const char* s = reinterpret_cast<const char*>(static_cast<uintptr_t>(a[0]));
            QueuedEvent ev{};
            ev.kind = EvKind::PrintNow;
            CopySafeStr(ev.name, sizeof(ev.name), s);
            ev.a = a[1];
            if (ev.name[0] != '\0') self.PushEvent(ev);
        }
        if (self.slots_[5].orig) self.slots_[5].orig(ctx);
    }

    static void __cdecl HookPrintHelp(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 1) {
            const char* s = *reinterpret_cast<const char* const*>(ctx->m_pArgs);
            QueuedEvent ev{};
            ev.kind = EvKind::PrintHelp;
            CopySafeStr(ev.name, sizeof(ev.name), s);
            if (ev.name[0] != '\0') self.PushEvent(ev);
        }
        if (self.slots_[6].orig) self.slots_[6].orig(ctx);
    }

    static void __cdecl HookSetStateOfClosestDoorOfType(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 6) {
            const uint32_t* u = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            const float*    f = reinterpret_cast<const float*>(ctx->m_pArgs);
            QueuedEvent ev{};
            ev.kind = EvKind::DoorState;
            ev.a = u[0]; // modelHash
            ev.x = f[1]; ev.y = f[2]; ev.z = f[3];
            ev.b = u[4]; // locked
            ev.f = f[5]; // heading/openRatio
            if (ev.a != 0) self.PushEvent(ev);
        }
        if (self.slots_[14].orig) self.slots_[14].orig(ctx);
    }

    static void __cdecl HookSwapNearestBuildingModel(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 6) {
            const float*    f = reinterpret_cast<const float*>(ctx->m_pArgs);
            const uint32_t* u = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            QueuedEvent ev{};
            ev.kind = EvKind::BuildingSwap;
            ev.x = f[0]; ev.y = f[1]; ev.z = f[2]; ev.f = f[3];
            ev.a = u[4]; // fromModel
            ev.b = u[5]; // toModel
            if (ev.a != 0 && ev.b != 0) self.PushEvent(ev);
        }
        if (self.slots_[16].orig) self.slots_[16].orig(ctx);
    }

    static void __cdecl HookStartScriptFire(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 5) {
            const float*    f = reinterpret_cast<const float*>(ctx->m_pArgs);
            const uint32_t* u = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            QueuedEvent ev{};
            ev.kind = EvKind::ScriptFire;
            ev.x = f[0]; ev.y = f[1]; ev.z = f[2];
            ev.a = u[3]; // maxChildren
            ev.b = u[4]; // isGasFire
            self.PushEvent(ev);
        }
        if (self.slots_[17].orig) self.slots_[17].orig(ctx);
    }

    static void __cdecl HookPrintBig(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 3) {
            const uint32_t* u = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            const char* s = reinterpret_cast<const char*>(static_cast<uintptr_t>(u[0]));
            QueuedEvent ev{};
            ev.kind = EvKind::PrintBig;
            ev.a = u[1]; // duration
            ev.b = u[2]; // style
            CopySafeStr(ev.name, sizeof(ev.name), s);
            if (ev.name[0] != '\0') self.PushEvent(ev);
        }
        if (self.slots_[18].orig) self.slots_[18].orig(ctx);
    }

    static void __cdecl HookPrintBigQ(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 3) {
            const uint32_t* u = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            const char* s = reinterpret_cast<const char*>(static_cast<uintptr_t>(u[0]));
            QueuedEvent ev{};
            ev.kind = EvKind::PrintBigQ;
            ev.a = u[1];
            ev.b = u[2];
            CopySafeStr(ev.name, sizeof(ev.name), s);
            if (ev.name[0] != '\0') self.PushEvent(ev);
        }
        if (self.slots_[19].orig) self.slots_[19].orig(ctx);
    }

    static void __cdecl HookPrint(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 2) {
            const uint32_t* u = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            const char* s = reinterpret_cast<const char*>(static_cast<uintptr_t>(u[0]));
            QueuedEvent ev{};
            ev.kind = EvKind::PrintQueued;
            ev.a = u[1]; // duration
            CopySafeStr(ev.name, sizeof(ev.name), s);
            if (ev.name[0] != '\0') self.PushEvent(ev);
        }
        if (self.slots_[20].orig) self.slots_[20].orig(ctx);
    }

    static void __cdecl HookClearPrints(NativeContext* ctx) {
        auto& self = Instance();
        if (self.captureEnabled_.load(std::memory_order_relaxed)) {
            QueuedEvent ev{};
            ev.kind = EvKind::ClearPrints;
            self.PushEvent(ev);
        }
        if (self.slots_[21].orig) self.slots_[21].orig(ctx);
    }

    static void CaptureCreateObject(ScriptEnvSync& self, NativeContext* ctx, int slotIdx, bool noOffset) {
        bool cap = (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 5);
        uint32_t model = 0;
        float ox = 0.0f, oy = 0.0f, oz = 0.0f;
        const int32_t* outPtr = nullptr;
        if (cap) {
            const uint32_t* u = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            const float*    f = reinterpret_cast<const float*>(ctx->m_pArgs);
            model  = u[0];
            ox = f[1]; oy = f[2]; oz = f[3];
            outPtr = reinterpret_cast<const int32_t*>(static_cast<uintptr_t>(u[4]));
        }
        if (self.slots_[slotIdx].orig) self.slots_[slotIdx].orig(ctx);
        if (cap && model != 0 && outPtr && IsReadableMemory(outPtr, sizeof(int32_t))) {
            int32_t h = *outPtr;
            if (h != 0) {
                QueuedEvent ev{};
                ev.kind = EvKind::ObjCreate;
                ev.a = model;
                ev.b = static_cast<uint32_t>(h);
                ev.x = ox; ev.y = oy; ev.z = oz;
                ev.f = noOffset ? 1.0f : 0.0f;
                self.PushEvent(ev);
            }
        }
    }

    static void __cdecl HookCreateObject(NativeContext* ctx) {
        CaptureCreateObject(Instance(), ctx, 22, false);
    }

    static void __cdecl HookCreateObjectNoOffset(NativeContext* ctx) {
        CaptureCreateObject(Instance(), ctx, 23, true);
    }

    static void __cdecl HookDeleteObject(NativeContext* ctx) {
        auto& self = Instance();
        int32_t h = 0;
        if (self.captureEnabled_.load(std::memory_order_relaxed) && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 1) {
            const uint32_t* u = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            const int32_t* pObj = reinterpret_cast<const int32_t*>(static_cast<uintptr_t>(u[0]));
            if (pObj && IsReadableMemory(pObj, sizeof(int32_t))) {
                h = *pObj;
            }
        }
        if (self.slots_[24].orig) self.slots_[24].orig(ctx);
        if (h != 0) {
            QueuedEvent ev{};
            ev.kind = EvKind::ObjDelete;
            ev.b = static_cast<uint32_t>(h);
            self.PushEvent(ev);
        }
    }

    static void __cdecl HookCreatePickup(NativeContext* ctx) {
        auto& self = Instance();
        bool cap = (self.captureEnabled_.load(std::memory_order_relaxed) &&
                    ctx && ctx->m_pArgs && ctx->m_nArgCount >= 6);
        uint32_t model = 0, ptype = 0;
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        const int32_t* outPtr = nullptr;
        if (cap) {
            const uint32_t* u = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            const float*    f = reinterpret_cast<const float*>(ctx->m_pArgs);
            model  = u[0];
            ptype  = u[1];
            px = f[2]; py = f[3]; pz = f[4];
            outPtr = reinterpret_cast<const int32_t*>(static_cast<uintptr_t>(u[5]));
        }
        if (self.slots_[25].orig) self.slots_[25].orig(ctx);
        if (cap && outPtr && IsReadableMemory(outPtr, sizeof(int32_t))) {
            int32_t h = *outPtr;
            if (h != 0) {
                QueuedEvent ev{};
                ev.kind = EvKind::PickupCreate;
                ev.a = model;
                ev.b = static_cast<uint32_t>(h);
                ev.x = px; ev.y = py; ev.z = pz;
                ev.f = static_cast<float>(ptype);
                self.PushEvent(ev);
            }
        }
    }

    static void __cdecl HookRemovePickup(NativeContext* ctx) {
        auto& self = Instance();
        int32_t h = 0;
        if (self.captureEnabled_.load(std::memory_order_relaxed) &&
            ctx && ctx->m_pArgs && ctx->m_nArgCount >= 1) {
            const uint32_t* u = reinterpret_cast<const uint32_t*>(ctx->m_pArgs);
            h = static_cast<int32_t>(u[0]); // pickup handle passed BY VALUE
        }
        if (self.slots_[26].orig) self.slots_[26].orig(ctx);
        if (h != 0) {
            QueuedEvent ev{};
            ev.kind = EvKind::PickupRemove;
            ev.b = static_cast<uint32_t>(h);
            self.PushEvent(ev);
        }
    }

    static void __cdecl HookIsCharInCar(NativeContext* ctx) {
        auto& self = Instance();
        if (ctx && ctx->m_pArgs && ctx->m_nArgCount >= 2) {
            const int32_t ped = *reinterpret_cast<const int32_t*>(ctx->m_pArgs);
            // This native dereferences the ped even when its handle no longer resolves.
            if (!IVHooks::Instance().IsValidPedHandle(ped)) {
                if (ctx->m_pReturn) *reinterpret_cast<uint32_t*>(ctx->m_pReturn) = 0;
                if (!self.loggedStaleCharInCar_.exchange(true, std::memory_order_relaxed)) {
                    GCIV_LOG("ScriptEnvSync: IS_CHAR_IN_CAR ignored expired ped handle=%d", ped);
                }
                return;
            }
        }
        if (self.slots_[kCharInCarSlot].orig) self.slots_[kCharInCarSlot].orig(ctx);
    }

    void PollHostLoadedGxts(uint32_t nowMs, NetClient& net, float lx, float ly, float lz, bool force) {
        if (!net.IsConnected()) return;
        if (!force && lastGxtPollMs_ != 0 && (nowMs - lastGxtPollMs_) < 400u) return;
        lastGxtPollMs_ = nowMs;

        uintptr_t exeBase = IVHooks::Instance().GetExeBase();
        if (exeBase == 0) return;
        // Verified against GTAIV.exe 1.2.0.59 (0x00B91334 & 0x008C5FE0):
        // g_TheText = exeBase + 0xD6BFF0; slotLoaded[0..13] at +0xF0; slotName[0..13][8] at +0x1EC.
        const uint8_t* textBase = reinterpret_cast<const uint8_t*>(exeBase + 0x00D6BFF0u);
        const uint8_t* loadedArr = textBase + 0xF0u;
        const char*    namesArr  = reinterpret_cast<const char*>(textBase + 0x1ECu);
        if (!IsReadableMemory(loadedArr, 14) || !IsReadableMemory(namesArr, 14 * 8)) return;

        for (uint32_t slot = 0; slot < 14u; ++slot) {
            if (loadedArr[slot] == 0) continue;
            char name[9]{};
            bool valid = true;
            for (int i = 0; i < 8; ++i) {
                unsigned char c = static_cast<unsigned char>(namesArr[slot * 8u + static_cast<uint32_t>(i)]);
                if (c == 0) break;
                if (c < 0x21 || c > 0x7E) { valid = false; break; }
                name[i] = static_cast<char>(c);
            }
            if (!valid || name[0] == '\0') continue;
            std::string n(name);
            auto it = activeHostGxts_.find(slot);
            if (it == activeHostGxts_.end() || it->second != n) {
                activeHostGxts_[slot] = n;
                char buf[56];
                std::snprintf(buf, sizeof(buf), "GXT:%u:%s", slot, n.c_str());
                SendSysCmd(net, 0, buf, lx, ly, lz, 0, slot);
                GCIV_LOG("ScriptEnvSync: Host g_TheText[%u]='%s' -> relaying", slot, n.c_str());
                telem::EmitEvent(net, lx, ly, lz, "SCR_GXT %u %s", slot, n.c_str());
            }
        }
    }

    using FindBuildingFn = void* (__cdecl*)(float x, float y, float z, float radius, uint32_t modelHash);

    void LocateFindBuildingFn() {
        if (findBuildingFn_) return;
        // Dynamically follow SWAP_NEAREST_BUILDING_MODEL (0x5E077484, slots_[16].orig):
        //   orig+0x3A: E8 rel32 -> SwapBuildingImpl (0x00A07950)
        //   impl+0x3A: E8 rel32 -> FindNearestBuildingWithModel (0x00A07C30)
        const uint8_t* orig = reinterpret_cast<const uint8_t*>(slots_[16].orig);
        if (!orig || !IsReadableMemory(orig, 0x42)) return;
        if (orig[0x3A] != 0xE8) return;
        int32_t rel1 = 0;
        std::memcpy(&rel1, orig + 0x3B, sizeof(rel1));
        const uint8_t* impl = orig + 0x3F + rel1;
        if (!IsReadableMemory(impl, 0x42) || impl[0x3A] != 0xE8) return;
        int32_t rel2 = 0;
        std::memcpy(&rel2, impl + 0x3B, sizeof(rel2));
        const uint8_t* findFn = impl + 0x3F + rel2;
        if (!IsReadableMemory(findFn, 16)) return;
        findBuildingFn_ = reinterpret_cast<FindBuildingFn>(const_cast<uint8_t*>(findFn));
    }

    bool HasBuildingModelNear(float x, float y, float z, float radius, uint32_t modelHash) const {
        if (!findBuildingFn_ || modelHash == 0) return false;
        return findBuildingFn_(x, y, z, radius, modelHash) != nullptr;
    }

    void PollHostLandmarkBuildings(uint32_t nowMs, NetClient& net, float lx, float ly, float lz) {
        if (!net.IsConnected()) return;
        if (lastLandmarkPollMs_ != 0 && (nowMs - lastLandmarkPollMs_) < 2000u) return;
        lastLandmarkPollMs_ = nowMs;
        if (!findBuildingFn_) LocateFindBuildingFn();

        // Exact coordinates & model hashes verified from pc/data/maps/east/brook_s.wpl + east_xr.ide + brook_s.ide:
        //   Roman's Cab Depot:      (808.31, -273.73, 18.34) rh5a_ksun <-> rh5aburnt_ksun (+ LOD)
        //   Roman's Hove Beach Apt: (886.09, -497.56, 24.08) rt4_she_ksun <-> rt4_she_fire_ksun
        for (const auto& lm : kLandmarks_) {
            float dx = lm.x - lx, dy = lm.y - ly, dz = lm.z - lz;
            if ((dx * dx + dy * dy + dz * dz) > 220.0f * 220.0f) continue;
            uint32_t intactH = iv::Joaat(lm.intactName);
            uint32_t burntH  = iv::Joaat(lm.burntName);
            bool hostIntact = false;
            bool hostBurnt  = false;
            if (findBuildingFn_) {
                hostIntact = HasBuildingModelNear(lm.x, lm.y, lm.z, 75.0f, intactH);
                hostBurnt  = HasBuildingModelNear(lm.x, lm.y, lm.z, 75.0f, burntH);
            } else {
                uint32_t intr = 0;
                iv::GetInteriorAtCoords(lm.intrX, lm.intrY, lm.intrZ, &intr);
                hostIntact = (intr != 0);
                hostBurnt  = !hostIntact;
            }
            if (!hostIntact && !hostBurnt) continue;
            uint32_t fromM = hostIntact ? burntH  : intactH;
            uint32_t toM   = hostIntact ? intactH : burntH;
            uint64_t key    = (static_cast<uint64_t>(fromM) << 32) | static_cast<uint64_t>(toM);
            uint64_t revKey = (static_cast<uint64_t>(toM) << 32) | static_cast<uint64_t>(fromM);
            if (!activeHostSwaps_.count(key)) {
                activeHostSwaps_.erase(revKey);
                activeHostSwaps_[key] = SwapRecord{ lm.x, lm.y, lm.z, 75.0f, fromM, toM };
                char buf[52];
                std::snprintf(buf, sizeof(buf), "BS:%X:%X:75", fromM, toM);
                SendSysCmd(net, 0, buf, lm.x, lm.y, lm.z, 0, fromM);
                GCIV_LOG("ScriptEnvSync: Host landmark '%s' (0x%X -> 0x%X probe=%d)",
                         hostIntact ? lm.intactName : lm.burntName, fromM, toM, findBuildingFn_ ? 1 : 0);
                telem::EmitEvent(net, lm.x, lm.y, lm.z, "SCR_LM %s %X->%X",
                                 hostIntact ? lm.intactName : lm.burntName, fromM, toM);
            }
        }
    }

    struct LandmarkPair {
        float x, y, z;
        float intrX, intrY, intrZ;
        const char* intactName;
        const char* burntName;
    };
    static constexpr LandmarkPair kLandmarks_[3] = {
        { 808.31f, -273.73f, 18.34f, 815.5f, -256.0f, 15.5f, "rh5a_ksun",      "rh5aburnt_ksun"      }, // Roman's Cab Depot
        { 808.31f, -273.73f, 18.34f, 815.5f, -256.0f, 15.5f, "lod_rh5a2_ksun", "lod_rh5aburnt_ksun"  }, // Roman's Cab Depot LOD
        { 886.09f, -497.56f, 24.08f, 891.0f, -499.0f, 19.4f, "rt4_she_ksun",   "rt4_she_fire_ksun"   }, // Roman's Hove Beach Apt
    };
    struct SwapLogEntry {
        uint32_t fromM = 0, toM = 0;
        bool     hadFrom = false, hasTo = false;
        float    x = 0.0f, y = 0.0f, z = 0.0f;
    };

    bool              installed_ = false;
    uint8_t*          skipPatchAddr_ = nullptr;
    bool              skipBlocked_ = false;
    FindBuildingFn    findBuildingFn_ = nullptr;
    std::vector<SwapLogEntry> pendingPartnerSwapLogs_;
    HookSlot          slots_[kNumHooks]{};
    std::atomic<bool> captureEnabled_{ false };
    std::atomic<bool> loggedStaleCharInCar_{ false };

    QueuedEvent           queue_[kQueueCap]{};
    std::atomic<uint32_t> qHead_{ 0 };
    std::atomic<uint32_t> qTail_{ 0 };

    std::set<std::string> activeHostIpls_;
    std::map<uint32_t, std::string> activeHostGxts_;
    std::map<uint64_t, DoorRecord> activeHostDoors_;
    std::map<uint64_t, SwapRecord> activeHostSwaps_;
    std::map<uint64_t, SwapRecord> partnerSwaps_;
    ScriptObjPickupSync objPickup_;
    ConversationSync    convSync_;
    int32_t  lastRelayedCash_    = -1;
    uint32_t lastCashPollMs_     = 0;
    uint32_t lastGxtPollMs_      = 0;
    uint32_t lastLandmarkPollMs_ = 0;
    uint32_t lastPartnerSwapMs_  = 0;
    uint32_t lastFirePollMs_     = 0;
    uint32_t lastFireRelayMs_   = 0;
    uint32_t lastHostFireCount_ = 0;
    std::set<std::string> partnerLoadedIpls_;
    std::set<std::string> pendingPartnerIplRemovals_;
    std::string lastPrintKey_;
    uint32_t    lastPrintMs_ = 0;
    std::string lastHelpKey_;
    uint32_t    lastHelpMs_ = 0;
    std::string lastBigKey_;
    uint32_t    lastBigMs_ = 0;
    bool     hasExtraRoom_ = false;
    std::string extraRoomScene_;
    float    extraRoomX_ = 0.0f, extraRoomY_ = 0.0f, extraRoomZ_ = 0.0f;
    bool     partnerHasExtraRoom_ = false;
    float    partnerExtraX_ = 0.0f, partnerExtraY_ = 0.0f, partnerExtraZ_ = 0.0f;
    float    lastRelayedLscX_ = 0.0f, lastRelayedLscY_ = 0.0f, lastRelayedLscZ_ = 0.0f;
    uint32_t lastRelayedLscMs_ = 0;
};

} // namespace gciv
