#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "config.hpp"
#include "net_client.hpp"
#include "char_studio.hpp"
#include "world_sync.hpp"
#include "partner_ride.hpp"
#include "hud_menu.hpp"
#include "../shared/protocol.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

namespace gciv {

class GrandCoopIVApp {
public:
    static GrandCoopIVApp& Instance() {
        static GrandCoopIVApp inst;
        return inst;
    }

    void InitializeOnThread(HMODULE hMod) {
        Logger::Instance().Init(hMod);
        GCIV_LOG("Grand Coop IV client initializing (GTA IV CE 1.2.0.59)...");

        cfg_.Load();

        auto toastCb = [this](const std::string& msg) {
            hud_.PushToast(msg);
        };
        studio_.SetToastCallback(toastCb);
        world_.SetToastCallback(toastCb);
        ride_.SetToastCallback(toastCb);

        // Wait briefly for game image init and FusionFix hook installation before chaining CGameProcess
        for (int i = 0; i < 15 && !shuttingDown_.load(); ++i) {
            Sleep(100);
        }
        if (shuttingDown_.load()) return;

        bool resolved = false;
        for (int attempt = 0; attempt < 5 && !shuttingDown_.load(); ++attempt) {
            if (IVHooks::Instance().ResolvePatterns()) {
                resolved = true;
                break;
            }
            Sleep(500);
        }

        if (!resolved) {
            GCIV_LOG("ERROR: Failed to resolve GTA IV 1.2.0.59 patterns; plugin inactive.");
            return;
        }

        if (!IVHooks::Instance().InstallGameProcessHook(&GrandCoopIVApp::OnGameTickStatic)) {
            GCIV_LOG("ERROR: Failed to install CGameProcess hook.");
            return;
        }
        IVHooks::Instance().InstallCrashLogger();

        GCIV_LOG("Grand Coop IV initialized and hooked cleanly.");
    }

    void Shutdown() {
        shuttingDown_.store(true);
        IVHooks::Instance().RemoveCrashLogger();
        IVHooks::Instance().RemoveGameProcessHook();
        hud_.Shutdown();
        net_.Shutdown();
        Logger::Instance().Shutdown();
    }

    static void OnGameTickStatic() {
        Instance().OnGameTick();
    }

private:
    void OnGameTick() {
        if (shuttingDown_.load()) return;
        if (inTick_.exchange(true)) return;

        uint32_t nowMs = GetTickCount();
        float dt = (lastTickMs_ == 0)
            ? 0.016f
            : Math::Clamp(static_cast<float>(nowMs - lastTickMs_) * 0.001f, 0.001f, 0.1f);
        lastTickMs_ = nowMs;

        // Always skip world/native work during loading screens or pause menu
        if (IVHooks::Instance().IsLoadscreenShown()) {
            inTick_.store(false);
            return;
        }

        // Verify native table is live and player ped exists
        iv::Ped localPed = iv::GetLocalPlayerPed();
        if (!iv::DoesCharExist(localPed)) {
            inTick_.store(false);
            return;
        }

        if (iv::IsPauseMenuActive()) {
            inTick_.store(false);
            return;
        }

        // First live frame in Liberty City
        if (!firstWorldTickDone_) {
            firstWorldTickDone_ = true;
            hud_.PushToast("Grand Coop IV ready - F9 Connect | F7 Menu | F8 Ride | F6 Studio");
            if (cfg_.autoConnect && net_.GetState() == NetState::Disconnected) {
                uint8_t ep = static_cast<uint8_t>(IVHooks::Instance().GetCurrentEpisodeMemory());
                net_.Connect(cfg_.serverIp, cfg_.serverPort, cfg_.username, ep);
            }
        }

        // Poll UDP network packets
        IVHooks::Instance().SetTickPhase("net.Poll");
        net_.Poll(nowMs, [this, nowMs](const PacketHeader& hdr, const uint8_t* data, size_t len) {
            HandlePacket(hdr, data, len, nowMs);
        });

        // Detect disconnect transition & clean up remote/partner state
        bool isConn = net_.IsConnected();
        if (wasConnected_ && !isConn) {
            world_.ResetAll();
            ride_.Reset();
            studio_.OnDisconnected();
            hud_.PushToast(net_.GetStatusText());
        }
        wasConnected_ = isConn;

        // Tick subsystems
        IVHooks::Instance().SetTickPhase("studio.Tick");
        studio_.Tick(nowMs, isConn, net_.IsHost());
        IVHooks::Instance().SetTickPhase("world.Tick");
        world_.Tick(nowMs, dt, net_, studio_, cfg_);
        IVHooks::Instance().SetTickPhase("ride.Tick");
        ride_.Tick(nowMs, net_, world_);
        IVHooks::Instance().SetTickPhase("hud.Tick");
        hud_.Tick(nowMs, cfg_, net_, world_, ride_, studio_);
        IVHooks::Instance().SetTickPhase("idle");

        inTick_.store(false);
    }

    void HandlePacket(const PacketHeader& hdr, const uint8_t* data, size_t len, uint32_t nowMs) {
        MsgType type = static_cast<MsgType>(hdr.type);
        const uint32_t localId = net_.GetLocalPlayerId();
        const bool isHost = net_.IsHost();

        switch (type) {
            case MsgType::Welcome: {
                if (len < sizeof(WelcomePayload)) break;
                WelcomePayload w{};
                std::memcpy(&w, data, sizeof(w));
                char srv[49] = {};
                std::memcpy(srv, w.serverName, 48);
                std::string role = (w.isHost != 0 || w.playerId == w.hostPlayerId) ? "Mission Host" : "Co-op Partner";
                hud_.PushToast(std::string("Connected to ") + (srv[0] ? srv : "Grand Coop IV") + " as " + role);
                studio_.OnConnected(net_);
                break;
            }
            case MsgType::PlayerJoin: {
                if (len < sizeof(PlayerJoinPayload)) break;
                PlayerJoinPayload p{};
                std::memcpy(&p, data, sizeof(p));
                world_.OnPlayerJoin(p, localId);
                break;
            }
            case MsgType::PlayerLeave: {
                if (len < sizeof(PlayerLeavePayload)) break;
                PlayerLeavePayload p{};
                std::memcpy(&p, data, sizeof(p));
                world_.OnPlayerLeave(p.playerId);
                studio_.RemoveRemoteProfile(p.playerId);
                break;
            }
            case MsgType::RoleUpdate: {
                if (len < sizeof(RoleUpdatePayload)) break;
                RoleUpdatePayload r{};
                std::memcpy(&r, data, sizeof(r));
                char hname[33] = {};
                std::memcpy(hname, r.hostUsername, 32);
                world_.OnRoleUpdate(r.hostPlayerId);
                studio_.OnRoleChanged(r.hostPlayerId == localId);
                if (r.hostPlayerId == localId) {
                    hud_.PushToast("You are now the Mission Host!");
                } else {
                    hud_.PushToast(std::string("Mission Host is now ") + (hname[0] ? hname : "another player"));
                }
                break;
            }
            case MsgType::PlayerState: {
                if (len < sizeof(PlayerStatePayload)) break;
                PlayerStatePayload ps{};
                std::memcpy(&ps, data, sizeof(ps));
                world_.OnPlayerState(ps, localId, nowMs);
                break;
            }
            case MsgType::WorldState: {
                if (len < sizeof(WorldStatePayload)) break;
                WorldStatePayload ws{};
                std::memcpy(&ws, data, sizeof(ws));
                world_.OnWorldState(ws, isHost);
                break;
            }
            case MsgType::VehicleBatch: {
                if (len < sizeof(VehicleBatchPayload)) break;
                VehicleBatchPayload vb{};
                std::memcpy(&vb, data, sizeof(vb));
                world_.OnVehicleBatch(vb, hdr.senderId, localId, isHost, nowMs);
                break;
            }
            case MsgType::PedBatch: {
                if (len < sizeof(PedBatchPayload)) break;
                PedBatchPayload pb{};
                std::memcpy(&pb, data, sizeof(pb));
                world_.OnPedBatch(pb, isHost, nowMs);
                break;
            }
            case MsgType::BulletShot: {
                if (len < sizeof(BulletShotPayload)) break;
                BulletShotPayload bs{};
                std::memcpy(&bs, data, sizeof(bs));
                world_.OnBulletShot(bs, localId);
                break;
            }
            case MsgType::EntityDamage: {
                if (len < sizeof(EntityDamagePayload)) break;
                EntityDamagePayload dmg{};
                std::memcpy(&dmg, data, sizeof(dmg));
                world_.OnEntityDamage(dmg, isHost);
                break;
            }
            case MsgType::CoopCmd: {
                if (len < sizeof(CoopCmdPayload)) break;
                CoopCmdPayload cmd{};
                std::memcpy(&cmd, data, sizeof(cmd));
                ride_.OnCoopCmd(cmd, hdr.senderId, net_, world_, nowMs);
                break;
            }
            case MsgType::CutsceneEvent: {
                if (len < sizeof(CutsceneEventPayload)) break;
                CutsceneEventPayload ce{};
                std::memcpy(&ce, data, sizeof(ce));
                world_.OnCutsceneEvent(ce, isHost, cfg_, nowMs);
                break;
            }
            case MsgType::CharProfileData: {
                if (len < sizeof(CharProfilePayload)) break;
                CharProfilePayload cp{};
                std::memcpy(&cp, data, sizeof(cp));
                studio_.OnProfileData(cp, localId, isHost);
                break;
            }
            case MsgType::Disconnect: {
                world_.ResetAll();
                ride_.Reset();
                studio_.OnDisconnected();
                hud_.PushToast("Disconnected by server.");
                break;
            }
            default:
                break;
        }
    }

    std::atomic<bool> shuttingDown_{ false };
    std::atomic<bool> inTick_{ false };
    bool              firstWorldTickDone_ = false;
    bool              wasConnected_       = false;
    uint32_t          lastTickMs_         = 0;

    ClientConfig      cfg_;
    NetClient         net_;
    CharStudio        studio_;
    WorldSync         world_;
    PartnerRide       ride_;
    HudMenu           hud_;
};

static DWORD WINAPI InitThreadProc(LPVOID param) {
    GrandCoopIVApp::Instance().InitializeOnThread(static_cast<HMODULE>(param));
    return 0;
}

} // namespace gciv

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ulReason, LPVOID lpReserved) {
    (void)lpReserved;
    if (ulReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        HANDLE hThread = CreateThread(nullptr, 0, &gciv::InitThreadProc, hModule, 0, nullptr);
        if (hThread) {
            CloseHandle(hThread);
        }
    } else if (ulReason == DLL_PROCESS_DETACH) {
        gciv::GrandCoopIVApp::Instance().Shutdown();
    }
    return TRUE;
}
