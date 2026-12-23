#ifndef GCIV_PAYLOAD_DLL
#define GCIV_PAYLOAD_DLL
#endif

#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "config.hpp"
#include "crash_guard.hpp"
#include "net_client.hpp"
#include "loader_updater.hpp"
#include "first_person_camera.hpp"
#include "scripted_camera_sync.hpp"
#include "playtest_camera.hpp"
#include "story_mission_guard.hpp"
#include "keep_awake_key.hpp"
#include "mission_result_sync.hpp"
#include "partner_phone_guard.hpp"
#include "char_studio.hpp"
#include "loadout_persist.hpp"
#include "world_sync.hpp"
#include "world_sync_ext.hpp"
#include "partner_ride.hpp"
#include "hud_menu.hpp"
#include "../shared/protocol.hpp"
#include "../shared/loader_api.hpp"
#include "../shared/reconnect_policy.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

namespace gciv {

class GrandCoopIVPayload {
public:
    static GrandCoopIVPayload& Instance() {
        static GrandCoopIVPayload inst;
        return inst;
    }

    bool Init(const LoaderHostApi* api) {
        if (!IVHooks::Instance().AttachFromLoader(api)) {
            return false;
        }
        hostApi_            = *api;
        shuttingDown_.store(false);
        inTick_.store(false);
        wasConnected_       = false;
        hotReloadTriggered_ = false;
        pendingClientHash_  = 0;
        canHotSwap_         = false;
        lastTickMs_         = 0;

        GCIV_LOG("Payload: Grand Coop IV client initializing (hash=%08X%08X)...",
                 static_cast<uint32_t>(hostApi_.loadedPayloadHash >> 32),
                 static_cast<uint32_t>(hostApi_.loadedPayloadHash & 0xFFFFFFFFu));

        cfg_.Load();
        GCIV_LOG("RemoteProtagonist: %s", cfg_.remoteProtagonist ? "slot enabled" : "disabled");
        if (hostApi_.serverIp[0] != '\0') {
            cfg_.serverIp = hostApi_.serverIp;
        }
        if (hostApi_.serverPort != 0) {
            cfg_.serverPort = hostApi_.serverPort;
        }
        if (hostApi_.username[0] != '\0') {
            cfg_.username = ClientConfig::SanitizeUsername(hostApi_.username);
        }

        // Vectored crash guard + native-table script environment sync: registered here,
        // restored FIRST in Shutdown / DllMain(DETACH) so hot-reload never leaves dangling pointers.
        TickCrashGuard::Instance().Register();
        ScriptEnvSync::Instance().Install();
        StoryMissionGuard::Instance().Install();
        PartnerPhoneGuard::Instance().Install();
        PedDensityHold::Instance().Install();
        ScriptAttackOrders::Instance().Install();
        ScriptRoute::Instance().Install();
        ScriptEffectSync::Instance().Install();
        InstallKeepAwakeKey();
        MissionResultSync::Instance().Install();
        PlayerDamageFilter::Instance().Install();
        MissionCombatObjectives::Instance().Install();
#ifdef GCIV_PLAYTEST
        PlaytestScriptLaunch::Instance().Install();
#endif
        MissionVehicleSeats::Instance().Install([this](iv::Vehicle vehicle, uint16_t claims) {
            world_.YieldRemoteMissionSeats(vehicle, claims);
        }, [this](iv::Ped ped) {
            for (const auto& entry : world_.GetRemotePlayers()) {
                if (entry.second.ped == ped) return true;
            }
            return false;
        });

        auto toastCb = [this](const std::string& msg) {
            hud_.PushToast(msg);
        };
        studio_.SetToastCallback(toastCb);
        world_.SetToastCallback(toastCb);
        ride_.SetToastCallback(toastCb);
        hud_.SetOpenConnectMenuCallback([this]() {
            if (hostApi_.openLoaderConnectMenuFn) {
                hostApi_.openLoaderConnectMenuFn();
            }
        });

        initialized_ = true;
        world_.LoadReloadRideHandoff(cfg_);

        keepaliveStop_ = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        if (keepaliveStop_)
            keepaliveThread_ = CreateThread(nullptr, 0, &GrandCoopIVPayload::KeepaliveThreadProc, this, 0, nullptr);

        if (hostApi_.autoConnectNow != 0) {
            uint8_t ep = static_cast<uint8_t>(IVHooks::Instance().GetCurrentEpisodeMemory());
            reload::Take(world_.IncomingReload());
            if (!net_.Connect(cfg_.serverIp, cfg_.serverPort, cfg_.username, ep, &world_.IncomingReload())) {
                world_.IncomingReload().Clear();
                hud_.PushToast(net_.GetStatusText());
            }
        }

        GCIV_LOG("Payload: Grand Coop IV client ready (target=%s:%u user='%s').",
                 cfg_.serverIp.c_str(), cfg_.serverPort, cfg_.username.c_str());
        return true;
    }

    void OnTick() {
        if (!initialized_ || shuttingDown_.load()) return;
        if (inTick_.exchange(true)) return;

        canHotSwap_ = false;
        VehicleControls::Release(); // before anything can end this tick early: loading, a caught fault, a pause
        const uint32_t nowMs = GetTickCount();
        if (TickCrashGuard::Instance().IsTickPaused(nowMs)) {
            PollNetwork(nowMs, true);
            inTick_.store(false);
            return;
        }

        // GuardedTick resets `armed` on both the normal path and after a caught
        // fault (the VEH longjmps back into it), so inTick_ is always cleared.
        TickCrashGuard::Instance().GuardedTick([this]() { TickBody(); });
        TickCrashGuard::FaultReport fr{};
        if (TickCrashGuard::Instance().ConsumeFaultReport(fr) && net_.IsConnected()) {
            telem::EmitEvent(net_, 0.0f, 0.0f, 0.0f, "CRASH c=%lX ph=%s n=%X",
                             static_cast<unsigned long>(fr.code), fr.phase, fr.lastNative);
        }
        inTick_.store(false);
    }

    void TickBody() {
        uint32_t nowMs = GetTickCount();
        float dt = (lastTickMs_ == 0 || nowMs < lastTickMs_)
            ? 0.016f
            : Math::Clamp(static_cast<float>(nowMs - lastTickMs_) * 0.001f, 0.001f, 0.1f);
        lastTickMs_ = nowMs;

        // Keep the transport alive while the game is loading or replacing the local ped.
        // The queued story events are dispatched when gameplay can safely handle them.
        const bool loadscreen = IVHooks::Instance().IsLoadscreenShown();
#ifdef GCIV_PLAYTEST
        {
            static uint32_t tickLogMs = 0, ticks = 0;
            ++ticks;
            if (const size_t used = IVHooks::Instance().PedPoolUsed(); used >= 80 && nowMs - tickLogMs >= 250u) {
                GCIV_LOG("PedTrace: %u peds, ticks %u loadscreen %d ped %d scene %d faded in %d", static_cast<unsigned>(used), ticks, loadscreen,
                         iv::DoesCharExist(iv::GetLocalPlayerPed()), world_.IsCutsceneActive(), iv::IsScreenFadedIn());
                tickLogMs = nowMs;
                ticks = 0;
            }
        }
#endif
        if (loadscreen || !iv::DoesCharExist(iv::GetLocalPlayerPed())) {
            firstPerson_.OnLoadingOrMissingPed(loadscreen);
            world_.SuspendPlayerDamage(nowMs);
            PollNetwork(nowMs, true);
            return;
        }

        const bool pauseMenuOpen = iv::IsPauseMenuActive();

        // Poll UDP network packets (even while paused!)
        IVHooks::Instance().SetTickPhase("net.Poll");
        PollNetwork(nowMs, false);
        PartnerPhoneGuard::Instance().Tick();

        // Detect disconnect transition & clean up remote/partner state
        bool isConn = net_.IsConnected();
        if (wasConnected_ && !isConn) {
            firstPerson_.Reset(world_.IsCutsceneActive());
            scriptedCamera_.ResetSession(world_.IsCutsceneActive());
            ride_.RememberRide(world_);
            PedDensityHold::Instance().Forget(); // ResetAll puts the streets back to normal
            world_.ResetAll();
            ride_.Reset();
            studio_.OnDisconnected();
            hud_.PushToast(net_.GetStatusText());
        }
        wasConnected_ = isConn;
        if (net_.TakeLost()) reconnect_.Lost(nowMs);
        const bool left = net_.TakeLeft();
        if (left) ride_.ForgetRide();
        if (left || isConn) reconnect_.Stop();
        if (net_.GetState() == NetState::Disconnected && reconnect_.Due(nowMs)) {
            net_.Connect(net_.ServerAddress(), cfg_.serverPort, cfg_.username,
                         static_cast<uint8_t>(IVHooks::Instance().GetCurrentEpisodeMemory()));
        }

        // Tick subsystems (skip HUD menu hotkeys/drawing while GTA pause menu is open)
        IVHooks::Instance().SetTickPhase("studio.Tick");
        studio_.Tick(nowMs, isConn, net_.IsHost(), world_.IsCutsceneActive(), &net_);
        IVHooks::Instance().SetTickPhase("world.PedRoom");
        {
            const iv::Ped me = iv::GetLocalPlayerPed();
            float x = 0, y = 0, z = 0;
            if (iv::DoesCharExist(me)) iv::GetCharCoordinates(me, &x, &y, &z);
            PedDensityHold::Instance().Tick(nowMs, isConn && iv::DoesCharExist(me), x, y);
        }
        if (isConn) world_.KeepPedRoom();
        IVHooks::Instance().SetTickPhase("world.Tick");
        world_.Tick(nowMs, dt, net_, studio_, cfg_);
        const bool cutsceneActive = world_.IsCutsceneActive();
        loadout_.Tick(nowMs, isConn, net_.IsHost(), cutsceneActive, studio_.HasPendingModelLoad(),
                      studio_.MsSinceDisturbance(nowMs), net_, world_.Weapons());
#ifdef GCIV_PLAYTEST
        playtestCamera_.Tick(nowMs);
#endif
        IVHooks::Instance().SetTickPhase("mission.Camera");
        scriptedCamera_.Tick(nowMs, net_, cfg_.cutsceneSync,
                             cutsceneActive, world_.IsRegrouping(), pauseMenuOpen,
                             ScriptEnvSync::Instance().IsHostBowling(nowMs),
                             firstPerson_.OwnedCamera());
        world_.Weapons().SetScriptedView(scriptedCamera_.HostScriptedView());
        IVHooks::Instance().SetTickPhase("ride.Tick");
        if (!cutsceneActive) ride_.Tick(nowMs, net_, world_);
        if (!pauseMenuOpen) {
            IVHooks::Instance().SetTickPhase("hud.Tick");
            hud_.Tick(nowMs, cfg_, net_, world_, ride_, studio_);
        }
        IVHooks::Instance().SetTickPhase("firstPerson.Tick");
        firstPerson_.Tick(cfg_, isConn, cutsceneActive, world_.IsRegrouping(),
                          scriptedCamera_.IsActive(), pauseMenuOpen,
                          hud_.IsCharStudioOpen() || studio_.HasPendingModelLoad());
        IVHooks::Instance().SetTickPhase("idle");
        canHotSwap_ = reload::CanSwap(cutsceneActive, world_.IsRegrouping(), world_.IsRegroupHeld(), scriptedCamera_.IsActive());
        if (isConn && canHotSwap_ && !pauseMenuOpen && !pendingClientHash_ &&
            !studio_.HasPendingModelLoad() && loaderUpdater_.Tick(net_, nowMs)) {
            hud_.PushToast("Co-op loader updated - restart GTA IV to finish");
        }
        if (canHotSwap_ && pendingClientHash_ != 0 && !hotReloadTriggered_) {
            hotReloadTriggered_ = true;
            if (!net_.CanResume()) hud_.PushToast("Server updated Grand Coop IV - hot-reloading...");
            if (hostApi_.requestHotReloadFn) {
                hostApi_.requestHotReloadFn(pendingClientHash_, "Server pushed client update");
            }
        }
    }

    void Shutdown() {
        if (!initialized_) return;
        shuttingDown_.store(true);
        GCIV_LOG("Payload: Shutting down cleanly for unload/hot-reload...");

        // Stop keepalive thread BEFORE closing socket or unloading DLL
        if (keepaliveStop_) SetEvent(keepaliveStop_);
        if (keepaliveThread_) {
            WaitForSingleObject(keepaliveThread_, 2000);
            CloseHandle(keepaliveThread_);
            keepaliveThread_ = nullptr;
        }
        if (keepaliveStop_) {
            CloseHandle(keepaliveStop_);
            keepaliveStop_ = nullptr;
        }

        // Restore hooked native-table slots and vectored handler FIRST before any teardown/unload.
#ifdef GCIV_PLAYTEST
        PlaytestScriptLaunch::Instance().Uninstall();
        playtestCamera_.Release();
#endif
        MissionCombatObjectives::Instance().Uninstall();
        MissionVehicleSeats::Instance().Uninstall();
        PlayerDamageFilter::Instance().Uninstall();
        StoryMissionGuard::Instance().Uninstall();
        PartnerPhoneGuard::Instance().Uninstall();
        PedDensityHold::Instance().Release(); // while the game can still be called
        PedDensityHold::Instance().Uninstall();
        ScriptAttackOrders::Instance().Uninstall();
        ScriptRoute::Instance().Uninstall();
        ScriptEffectSync::Instance().Uninstall();
        MissionResultSync::Instance().Uninstall();
        ScriptEnvSync::Instance().Uninstall();
        VehicleControls::Release();
        TickCrashGuard::Instance().Unregister();

        // Preserve local player's current vehicle across hot-reload BEFORE disconnecting/cleaning up
        const bool wasHost = net_.IsHost();
        const auto access = reload::LoaderAccess();
        auto* handoff = access ? access() : nullptr;
        // Revision 2 distinguishes a completed push from F9 Disconnect
        // after a cancelled download. Older ASIs only signal via the request.
        if (access) hotReloadTriggered_ = handoff != nullptr;
        bool resume = hotReloadTriggered_ && net_.CanResume();
        if (resume) {
            if (handoff) {
                net_.PrepareReload(*handoff);
                world_.SaveReloadAvatars(*handoff);
                ScriptEnvSync::Instance().SaveReloadInteriors(handoff->interiors, wasHost);
            } else {
                reload::Handoff legacy;
                net_.PrepareReload(legacy);
                resume = reload::SaveLegacy(legacy);
            }
        }
        if (!IVHooks::Instance().IsLoadscreenShown()) {
            world_.SaveReloadRideHandoff(hotReloadTriggered_, wasHost, resume);
        }

        // Send Disconnect packet & close UDP socket cleanly
        net_.Shutdown(resume);

        // Clean up game entities, blips, Clean World density multipliers, screen fades, and UI controls
        if (!IVHooks::Instance().IsLoadscreenShown()) {
            iv::Ped localPed = iv::GetLocalPlayerPed();
            if (iv::DoesCharExist(localPed)) {
                const bool cutsceneActive = world_.IsCutsceneActive();
                firstPerson_.Reset(cutsceneActive);
                scriptedCamera_.ResetSession(cutsceneActive);
                world_.ResetAll(hotReloadTriggered_ ? WorldSync::ResetReason::HotReload
                                                    : WorldSync::ResetReason::Unload);
                ride_.Reset();
                studio_.OnDisconnected();
                hud_.Shutdown();
                // Keep Clean World density suppressed across a Partner hot-reload so GTA IV
                // doesn't spawn an ambient traffic/ped wave during the 1s reconnect window.
                if (!hotReloadTriggered_ || !cfg_.cleanWorld || wasHost) {
                    iv::SetCarDensityMultiplier(1.0f);
                    iv::SetRandomCarDensityMultiplier(1.0f);
                    iv::SetParkedCarDensityMultiplier(1.0f);
                    iv::SetPedDensityMultiplier(1.0f);
                    iv::SetScenarioPedDensityMultiplier(1.0f, 1.0f);
                }
                if (!cutsceneActive && !iv::IsScreenFadedIn()) {
                    iv::DoScreenFadeIn(250);
                    iv::SetPlayerControl(iv::GetPlayerId(), true);
                }
            } else {
                firstPerson_.Reset(false);
                scriptedCamera_.ResetSession(false);
                ride_.Reset();
            }
        } else {
            firstPerson_.ClearHandleOnly();
            ride_.Reset();
        }

        initialized_ = false;
        wasConnected_ = false;
        hotReloadTriggered_ = false;
        IVHooks::Instance().SetTickPhase("unloaded");
        GCIV_LOG("Payload: Shutdown complete.");
    }

    bool IsConnected() const {
        return initialized_ && net_.IsConnected();
    }

    bool IsMenuOpen() const {
        return initialized_ && hud_.IsMenuOpen();
    }

    bool CanHotSwap() const { return canHotSwap_; }

private:
    void PollNetwork(uint32_t nowMs, bool deferGameplay) {
        net_.Poll(nowMs, [this, nowMs](const PacketHeader& hdr, const uint8_t* data, size_t len) {
            HandlePacket(hdr, data, len, nowMs);
        }, deferGameplay);
        StoryMissionGuard::Instance().SetAuthority(net_.IsConnected(), net_.IsHost());
        PartnerPhoneGuard::Instance().SetAuthority(net_.IsConnected(), net_.IsHost());
        MissionResultSync::Instance().Tick(net_, net_.IsHost());
        MissionVehicleSeats::Instance().SetAuthority(net_.IsConnected() && net_.IsHost());
    }

    void HandlePacket(const PacketHeader& hdr, const uint8_t* data, size_t len, uint32_t nowMs) {
        MsgType type = static_cast<MsgType>(hdr.type);
        const uint32_t localId = net_.GetLocalPlayerId();
        const bool isHost = net_.IsHost();

        switch (type) {
            case MsgType::ClientManifestResp:
            case MsgType::ClientChunkData:
                if (hdr.senderId == 0) loaderUpdater_.Receive(type, data, len, nowMs);
                break;
            case MsgType::Welcome: {
                if (len < sizeof(WelcomePayload)) break;
                loaderUpdater_ = {};
                WelcomePayload w{};
                std::memcpy(&w, data, sizeof(w));
                if (!net_.Resumed()) {
                    const auto& server = net_.GetServerName();
                    hud_.PushToast("Connected to " + (server.empty() ? "Grand Coop IV" : server) +
                                   (isHost ? " as Mission Host" : " as Co-op Partner"));
                }
                ScriptEnvSync::Instance().OnAuthority(net_, nowMs);
                world_.OnWelcome(w.hostPlayerId, w.playerId, w.reserved);
                ScriptEnvSync::Instance().RestoreReloadInteriors(world_.IncomingReload().interiors, isHost);
                studio_.OnConnected(net_);
                break;
            }
            case MsgType::PlayerJoin: {
                if (len < sizeof(PlayerJoinPayload)) break;
                PlayerJoinPayload p{};
                std::memcpy(&p, data, sizeof(p));
                world_.OnPlayerJoin(p, localId);
                if (p.playerId != localId && !(p.reserved & reload::Snapshot)) {
                    studio_.OnPeerJoined(net_.IsHost());
                    if (net_.IsHost()) {
                        ScriptEnvSync::Instance().ReplayToPartners(net_, p.playerId);
                        world_.ReplayWeaponsToPartner(net_, p.playerId);
                    }
                }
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
                scriptedCamera_.OnRoleChanged(r.hostPlayerId, hdr.seq);
                ScriptEnvSync::Instance().OnAuthority(net_, nowMs);
                world_.OnRoleUpdate(r.hostPlayerId, localId, hdr.seq, nowMs);
                studio_.OnRoleChanged(r.hostPlayerId == localId, r.hostPlayerId);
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
                world_.OnPlayerState(ps, localId, nowMs, net_.GetHostPlayerId(), hdr.seq);
                break;
            }
            case MsgType::WorldState: {
                if (len < sizeof(WorldStatePayload)) break;
                WorldStatePayload ws{};
                std::memcpy(&ws, data, sizeof(ws));
                if (hdr.senderId == net_.GetHostPlayerId() &&
                    policy::TimeDiffMs(hdr.seq, net_.GetHostSinceSequence()) > 0)
                    world_.OnWorldState(ws, net_, nowMs);
                break;
            }
            case MsgType::VehicleBatch: {
                if (len < sizeof(VehicleBatchPayload)) break;
                VehicleBatchPayload vb{};
                std::memcpy(&vb, data, sizeof(vb));
                world_.OnVehicleBatch(vb, hdr.senderId, localId, isHost, nowMs);
                break;
            }
            case MsgType::MissionCamera: {
                if (isHost || len != sizeof(MissionCameraPayload)) break;
                MissionCameraPayload pose{};
                std::memcpy(&pose, data, sizeof(pose));
                scriptedCamera_.OnPose(pose, hdr.senderId, net_.GetHostPlayerId(), hdr.seq, nowMs);
                break;
            }
            case MsgType::PedBatch: {
                if (isHost || len < sizeof(PedBatchPayload) || hdr.senderId != net_.GetHostPlayerId() ||
                    policy::TimeDiffMs(hdr.seq, net_.GetHostSinceSequence()) <= 0) break;
                PedBatchPayload pb{};
                std::memcpy(&pb, data, sizeof(pb));
                world_.OnPedBatch(pb, hdr.senderId, hdr.seq, nowMs);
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
                if (!isHost && (hdr.senderId == 0 || hdr.senderId != net_.GetHostPlayerId() ||
                                hdr.senderId != dmg.attackerPlayerId || dmg.isVehicle != 1)) break;
                world_.OnEntityDamage(dmg, isHost);
                break;
            }
            case MsgType::PlayerHit: {
                if (len != sizeof(PlayerHitPayload) || hdr.senderId == 0 || hdr.senderId == localId) break;
                PlayerHitPayload hit{};
                std::memcpy(&hit, data, sizeof(hit));
                if (hit.targetPlayerId == localId) world_.OnPlayerHit(hit, hdr.senderId, nowMs);
                break;
            }
            case MsgType::CoopCmd: {
                if (len < sizeof(CoopCmdPayload)) break;
                CoopCmdPayload cmd{};
                std::memcpy(&cmd, data, sizeof(cmd));
                if (isHost && hdr.senderId == 0 && cmd.targetPlayerId && cmd.targetPlayerId != localId &&
                    cmd.kind == static_cast<uint8_t>(CoopCmdKind::NotifyToast) &&
                    std::memcmp(cmd.text, "@SYS:REPLAY", sizeof("@SYS:REPLAY")) == 0) {
                    studio_.OnPeerJoined(true);
                    ScriptEnvSync::Instance().ReplayToPartners(net_, cmd.targetPlayerId);
                    world_.ReplayWeaponsToPartner(net_, cmd.targetPlayerId);
                    break;
                }
                if (cmd.kind == static_cast<uint8_t>(CoopCmdKind::NotifyToast) &&
                    std::memcmp(cmd.text, "@SYS:WANT", sizeof("@SYS:WANT")) == 0) {
                    if (isHost && hdr.senderId && hdr.senderId != localId && cmd.targetPlayerId == localId &&
                        policy::TimeDiffMs(hdr.seq, net_.GetHostSinceSequence()) > 0)
                        world_.OnWantedRise(cmd, nowMs);
                    break;
                }
                if (cmd.kind == static_cast<uint8_t>(CoopCmdKind::NotifyToast) &&
                    MissionResultSync::Apply(cmd, !isHost && hdr.senderId == net_.GetHostPlayerId(),
                                             [this](const char* text) { hud_.PushToast(text); })) break;
                if (cmd.kind == static_cast<uint8_t>(CoopCmdKind::NotifyToast) &&
                    std::strncmp(cmd.text, "@SYS:CNV2:", 10) == 0) {
                    ScriptEnvSync::Instance().OnConversationFragment(cmd, hdr.senderId, hdr.seq, net_, nowMs);
                    break;
                }
                if (cmd.kind == static_cast<uint8_t>(CoopCmdKind::NotifyToast) &&
                    std::strncmp(cmd.text, "@SYS:BPO:", 9) == 0) {
                    ScriptEnvSync::Instance().OnBowlingProp(cmd, hdr.senderId, hdr.seq, net_, nowMs);
                    break;
                }
                if (cmd.kind == static_cast<uint8_t>(CoopCmdKind::NotifyToast) &&
                    std::strncmp(cmd.text, "@SYS:CPRE:", 10) == 0) {
                    if (!isHost && hdr.senderId == net_.GetHostPlayerId() &&
                        policy::TimeDiffMs(hdr.seq, net_.GetHostSinceSequence()) > 0) {
                        world_.OnCutscenePreload(cmd, cfg_, studio_, nowMs, hdr.seq);
                    }
                    break;
                }
                if (!isHost && cmd.kind == static_cast<uint8_t>(CoopCmdKind::NotifyToast) &&
                    std::strncmp(cmd.text, "@SYS:HWRD:", 10) == 0) {
                    studio_.ReceiveHostWardrobe(cmd.text + 10, hdr.senderId, hdr.seq, net_);
                    break;
                }
                if (hdr.senderId == 0 && cmd.kind == static_cast<uint8_t>(CoopCmdKind::NotifyToast) &&
                    std::strncmp(cmd.text, "@SYS:LDS:", 9) == 0) {
                    cmd.text[sizeof(cmd.text) - 1] = '\0';
                    loadout_.OnServerSys(cmd.text + 5, isHost, world_.Weapons());
                    break;
                }
                const bool fromCurrentHost = !isHost && hdr.senderId == net_.GetHostPlayerId() &&
                    policy::TimeDiffMs(hdr.seq, net_.GetHostSinceSequence()) > 0;
                if (MissionVehicleSeats::Instance().Receive(cmd, fromCurrentHost, hdr.seq, nowMs)) break;
                ride_.OnCoopCmd(cmd, hdr.senderId, net_, world_, nowMs);
                break;
            }
            case MsgType::CutsceneEvent: {
                if (len < sizeof(CutsceneEventPayload)) break;
                CutsceneEventPayload ce{};
                std::memcpy(&ce, data, sizeof(ce));
                world_.OnCutsceneEvent(ce, cfg_, studio_, nowMs, hdr.seq);
                break;
            }
            case MsgType::CharProfileData: {
                if (len < sizeof(CharProfilePayload)) break;
                CharProfilePayload cp{};
                std::memcpy(&cp, data, sizeof(cp));
                studio_.OnProfileData(cp, localId, isHost, net_.Resumed());
                break;
            }
            case MsgType::ClientUpdateNotify: {
                if (len < sizeof(ClientUpdateNotifyPayload)) break;
                ClientUpdateNotifyPayload notify{};
                std::memcpy(&notify, data, sizeof(notify));
                if (notify.newPayloadHash != 0 &&
                    notify.newPayloadHash != hostApi_.loadedPayloadHash) {
                    pendingClientHash_ = notify.newPayloadHash;
                    GCIV_LOG("Payload: ClientUpdateNotify received (newHash=%08X%08X curHash=%08X%08X size=%u chunks=%u)",
                             static_cast<uint32_t>(notify.newPayloadHash >> 32),
                             static_cast<uint32_t>(notify.newPayloadHash & 0xFFFFFFFFu),
                             static_cast<uint32_t>(hostApi_.loadedPayloadHash >> 32),
                             static_cast<uint32_t>(hostApi_.loadedPayloadHash & 0xFFFFFFFFu),
                             static_cast<unsigned>(notify.totalBytes),
                             static_cast<unsigned>(notify.totalChunks));
                }
                break;
            }
            case MsgType::Disconnect: {
                firstPerson_.Reset(world_.IsCutsceneActive());
                scriptedCamera_.ResetSession(world_.IsCutsceneActive());
                ride_.RememberRide(world_);
                world_.ResetAll();
                ride_.Reset();
                studio_.OnDisconnected();
                if (!net_.IsConnected()) hud_.PushToast("Server refused the connection."); // a lost one is told in OnTick
                break;
            }
            default:
                break;
        }
    }

    static DWORD WINAPI KeepaliveThreadProc(LPVOID param) {
        auto* self = static_cast<GrandCoopIVPayload*>(param);
        while (self && !self->shuttingDown_.load()) {
            self->net_.SendKeepaliveFromThread(GetTickCount());
            if (WaitForSingleObject(self->keepaliveStop_, 250) != WAIT_TIMEOUT) break;
        }
        return 0;
    }

    LoaderHostApi     hostApi_{};
    bool              initialized_        = false;
    std::atomic<bool> shuttingDown_{ false };
    HANDLE            keepaliveStop_      = nullptr;
    HANDLE            keepaliveThread_    = nullptr;
    std::atomic<bool> inTick_{ false };
    bool              wasConnected_       = false;
    policy::Reconnect reconnect_;
    bool              hotReloadTriggered_ = false;
    bool              canHotSwap_          = false;
    uint64_t          pendingClientHash_   = 0;
    uint32_t          lastTickMs_         = 0;

    ClientConfig      cfg_;
    NetClient         net_;
    LoaderUpdater     loaderUpdater_;
    CharStudio        studio_;
    LoadoutPersist    loadout_;
    WorldSync         world_;
    ScriptedCameraSync scriptedCamera_;
#ifdef GCIV_PLAYTEST
    PlaytestCamera playtestCamera_;
#endif
    FirstPersonCamera firstPerson_;
    PartnerRide       ride_;
    HudMenu           hud_;
};

} // namespace gciv

extern "C" {

__declspec(dllexport) bool GCIV_Init(const gciv::LoaderHostApi* api) {
    return gciv::GrandCoopIVPayload::Instance().Init(api);
}

__declspec(dllexport) void GCIV_OnTick() {
    gciv::GrandCoopIVPayload::Instance().OnTick();
}

__declspec(dllexport) void GCIV_Shutdown() {
    gciv::GrandCoopIVPayload::Instance().Shutdown();
}

__declspec(dllexport) bool GCIV_IsConnected() {
    return gciv::GrandCoopIVPayload::Instance().IsConnected();
}

__declspec(dllexport) bool GCIV_IsMenuOpen() {
    return gciv::GrandCoopIVPayload::Instance().IsMenuOpen();
}

__declspec(dllexport) bool GCIV_CanHotSwap() {
    return gciv::GrandCoopIVPayload::Instance().CanHotSwap();
}

} // extern "C"

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ulReason, LPVOID lpReserved) {
    (void)lpReserved;
    if (ulReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
    } else if (ulReason == DLL_PROCESS_DETACH) {
        // Safety net: if the DLL is unmapped without GCIV_Shutdown, never
        // leave a dangling vectored handler pointer behind.
#ifdef GCIV_PLAYTEST
        gciv::PlaytestScriptLaunch::Instance().Uninstall();
#endif
        gciv::MissionCombatObjectives::Instance().Uninstall();
        gciv::MissionVehicleSeats::Instance().Uninstall();
        gciv::PlayerDamageFilter::Instance().Uninstall();
        gciv::StoryMissionGuard::Instance().Uninstall();
        gciv::PartnerPhoneGuard::Instance().Uninstall();
        gciv::PedDensityHold::Instance().Uninstall();
        gciv::ScriptAttackOrders::Instance().Uninstall();
        gciv::ScriptRoute::Instance().Uninstall();
        gciv::ScriptEffectSync::Instance().Uninstall();
        gciv::MissionResultSync::Instance().Uninstall();
        gciv::ScriptEnvSync::Instance().UninstallSilent();
        gciv::TickCrashGuard::Instance().UnregisterSilent();
    }
    return TRUE;
}
