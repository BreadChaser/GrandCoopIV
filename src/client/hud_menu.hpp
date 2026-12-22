#pragma once

#include "char_studio.hpp"
#include "config.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "partner_ride.hpp"
#include "playtest_hotkeys.hpp"
#include "playtest_follow.hpp"
#include "ui_theme.hpp"
#include "world_sync.hpp"
#include "../shared/bug_report_input_policy.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace gciv {

enum class ActiveMenu : uint8_t {
    None         = 0,
    Connect      = 1, // F9
    CoopMain     = 2, // F7 Main
    CharStudio   = 3, // F6 (Partners Only)
    BugReport    = 4, // F10 Live Bug Report text input
    CoopSquad    = 5, // F7 -> Squad & Mission Tools
    CoopRecovery = 6, // F7 -> Recovery & Tools
    CoopSettings = 7, // F7 -> Co-op Settings
};

class HudMenu {
public:
    using OpenConnectMenuFn = std::function<void()>;

    void SetOpenConnectMenuCallback(OpenConnectMenuFn fn) { openConnectMenuFn_ = std::move(fn); }
    bool IsMenuOpen() const { return activeMenu_ != ActiveMenu::None; }
    bool IsCharStudioOpen() const { return activeMenu_ == ActiveMenu::CharStudio; }

    void PushToast(const std::string& text) {
        uint32_t now = GetTickCount();
        // Avoid identical duplicate spam within 1.5s
        if (!toasts_.empty() && toasts_.back().text == text &&
            now >= toasts_.back().createdMs && (now - toasts_.back().createdMs < 1500)) {
            return;
        }
        toasts_.push_back({ text, now, 4200 });
        while (toasts_.size() > 4) toasts_.pop_front();
        GCIV_LOG("[Toast] %s", text.c_str());
    }

    void CloseMenu() {
        if (activeMenu_ != ActiveMenu::None) {
            activeMenu_   = ActiveMenu::None;
            editingField_ = -1;
            ReleaseControlsIfNeeded();
            ReleaseMenuCursorIfNeeded();
        }
    }

    void Shutdown() {
        CloseMenu();
        ReleaseMenuCursorIfNeeded();
    }

    void Tick(uint32_t nowMs, ClientConfig& cfg, NetClient& net,
              WorldSync& world, PartnerRide& ride, CharStudio& studio) {
        bool focused = IsGameWindowFocused();
        const EpisodeTheme& theme =
            GetEpisodeTheme(IVHooks::Instance().GetCurrentEpisodeMemory());

        // Enforce cutscene skip lock:
        //  - Block skip whenever F10 Bug Report modal is open (the game skips on Space, left click or pad A)
        //  - Block skip for Partners unless Host already skipped (so only Host controls cutscene skips)
        const bool inCutscene = world.IsCutsceneActive();
        const bool blockSkip =
            (activeMenu_ == ActiveMenu::BugReport && bugTyping_) ||
            (world.IsPartnerPlaybackActive() && !world.IsPartnerWaitingToSkipCutscene());
        ScriptEnvSync::Instance().SetCutsceneSkipBlocked(blockSkip);

        // Story cutscene: hide co-op HUD elements (pill, F7/F9/F6 menus, toasts),
        // EXCEPT keep F10 Bug Report fully usable so Tony & Partner can report cutscene issues live!
        if (inCutscene) {
            ReleaseMenuCursorIfNeeded();
            if (activeMenu_ != ActiveMenu::None && activeMenu_ != ActiveMenu::BugReport) {
                activeMenu_     = ActiveMenu::None;
                editingField_   = -1;
                controlsLocked_ = false;
            }
            if (activeMenu_ == ActiveMenu::BugReport) {
                RenderBugReportBox(nowMs, focused, cfg, net, world, theme);
            } else {
                if (world.IsPartnerWaitingToSkipCutscene()) {
                    DrawRectTL(0.30f, 0.89f, 0.40f, 0.036f, 12, 14, 18, 200);
                    DrawRectTL(0.30f, 0.89f, 0.40f, 0.003f, theme.accent.r, theme.accent.g, theme.accent.b, 240);
                    DrawTextLeft(0.315f, 0.897f, 0.23f, 0.32f, 245, 245, 250, 245,
                                 "Host moved on - press Space or (A) to skip");
                } else if (world.IsPartnerWaitingForHostCutscene()) {
                    DrawRectTL(0.30f, 0.89f, 0.40f, 0.036f, 12, 14, 18, 215);
                    DrawRectTL(0.30f, 0.89f, 0.40f, 0.003f, theme.accent.r, theme.accent.g, theme.accent.b, 240);
                    DrawTextLeft(0.325f, 0.897f, 0.23f, 0.32f, 245, 245, 250, 245,
                                 "Waiting for Host to finish cutscene...");
                }
                bool f10Just = focused && WasKeyJustPressed(VK_F10);
                if (focused && (WasKeyJustPressed(VK_F7) || WasKeyJustPressed(VK_F8) ||
                                WasKeyJustPressed(VK_F11) || WasKeyJustPressed('G'))) {
                    ignoredKeyPending_ = true;
                }
                PollAllKeys();
                if (f10Just) {
                    OpenBugReportInput();
                    ScriptEnvSync::Instance().SetCutsceneSkipBlocked(true);
                    RenderBugReportBox(nowMs, focused, cfg, net, world, theme);
                }
            }
            return;
        }

        if (policy::CutsceneHudPolicy::ShouldNoteIgnoredKeys(false, ignoredKeyPending_)) {
            ignoredKeyPending_ = false;
            PushToast("Hotkey ignored during the cutscene - press it again");
        }

        // 1. Global hotkeys (only when game window is focused and not typing in a text field;
        //    an idle bug-report panel does not own the keyboard)
        const bool bugIdle = activeMenu_ == ActiveMenu::BugReport && !bugTyping_;
        if (focused && editingField_ < 0 && (activeMenu_ != ActiveMenu::BugReport || bugIdle)) {
            bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
#ifdef GCIV_PLAYTEST
            const auto playtestToast = [this](const std::string& m) { PushToast(m); };
            PlaytestHotkeys::Instance().Tick(nowMs, playtestToast);
            std::vector<iv::Blip> playerBlips;
            for (const auto& kv : world.GetRemotePlayers()) {
                if (kv.second.blip != 0) playerBlips.push_back(kv.second.blip);
                if (kv.second.coordBlip != 0) playerBlips.push_back(kv.second.coordBlip);
            }
            ptFollow_.Tick(nowMs, playtestToast);
            // Edge-detect every playtest chord each tick (never short-circuited), so a held key
            // fires exactly once and a release always re-arms it.
            const auto chord = [&](size_t slot, int vk) {
                const bool down = ctrlDown && (GetAsyncKeyState(vk) & 0x8000) != 0;
                return ptKeys_.Press(slot, down);
            };
            const bool kF3 = chord(0, VK_F3), kF4 = chord(1, VK_F4), kF5 = chord(2, VK_F5),
                       kF6 = chord(3, VK_F6), kF7 = chord(4, VK_F7), kF8 = chord(5, VK_F8),
                       kF10 = chord(6, VK_F10), kF11 = chord(7, VK_F11), kF12 = chord(8, VK_F12),
                       kF2 = chord(9, VK_F2), kF1 = chord(10, VK_F1);
            if (kF1 || kF3 || kF4 || kF5 || kF6 || kF7 || kF8 || kF2 || kF10 || kF11 || kF12) PlaytestHotkeys::Instance().NoteChord(nowMs);
            if (!ctrlDown && (GetAsyncKeyState(VK_F11) & 0x8000)) PlaytestHotkeys::Instance().TraceRoom(nowMs);
            if (kF1) {
                PlaytestHotkeys::Instance().GoTo(nowMs, playtestToast, [&](float x, float y, float z) {
                    const iv::Ped me = iv::GetLocalPlayerPed();
                    if (!net.IsHost() || !iv::IsCharInAnyCar(me)) return false;
                    float nx = 0, ny = 0, nz = 0, heading = 0;
                    iv::GetClosestCarNodeWithHeading(x, y, z, &nx, &ny, &nz, &heading);
                    world.BeginVehicleWarp(x, y, z + 0.5f, heading, nowMs);
                    return true;
                });
            } else if (kF3) {
                if (net.IsHost()) PlaytestHotkeys::Instance().OpenSaveMenu(playtestToast);
            } else if (kF4) {
                std::vector<iv::Ped> remotePeds;
                for (const auto& kv : world.GetRemotePlayers()) {
                    if (kv.second.ped != 0) remotePeds.push_back(kv.second.ped);
                }
                PlaytestHotkeys::Instance().AimShot(nowMs, playtestToast, remotePeds, [&](iv::Ped p) {
                    return !net.IsHost() && world.IsSyncedPedReplica(p);
                }, [&](iv::Ped p) {
                    return world.SyncedPedLastCombatMs(p);
                }, world.GetLastWorldState());
            } else if (kF5) {
                PlaytestHotkeys::Instance().GiveTestWeapon(playtestToast);
            } else if (kF6) {
                std::vector<iv::Ped> players;
                for (const auto& kv : world.GetRemotePlayers()) players.push_back(kv.second.ped);
                if (net.IsHost() && !ptFollow_.Toggle(world.GetLastWorldState(), players, playtestToast))
                    PlaytestHotkeys::Instance().ToggleAutoDrive(nowMs, playtestToast, playerBlips);
            } else if (kF7) {
                if (net.IsHost()) PlaytestHotkeys::Instance().SpawnArena(nowMs, playtestToast);
            } else if (kF8) {
                if (net.IsHost()) PlaytestHotkeys::Instance().ClearArena(playtestToast);
            } else if (kF10) {
                PlaytestHotkeys::Instance().StripWeapons(playtestToast);
            } else if (kF11) {
                if (net.IsHost()) PlaytestHotkeys::Instance().RequestCar(nowMs, playtestToast);
            } else if (kF12) {
                if (net.IsHost()) PlaytestHotkeys::Instance().JumpToNextMissionBlip(nowMs, playtestToast, playerBlips);
            } else if (kF2) {
                if (net.IsHost()) PlaytestHotkeys::Instance().StartMissionScript(nowMs, playtestToast);
            } else if (ctrlDown) {
                PollAllKeys(); // a held chord must not fire the plain F7/F8/F11 handlers below
            } else
#endif
            if (WasKeyJustPressed(VK_F9)) {
#ifdef GCIV_PAYLOAD_DLL
                // Loader owns the F9 Connect / Auto-Updater UI; close any payload menu cleanly
                CloseMenu();
#else
                ToggleMenu(ActiveMenu::Connect);
#endif
            } else if (WasKeyJustPressed(VK_F7)) {
                if (activeMenu_ == ActiveMenu::CoopMain || activeMenu_ == ActiveMenu::CoopSquad ||
                    activeMenu_ == ActiveMenu::CoopRecovery || activeMenu_ == ActiveMenu::CoopSettings) {
                    CloseMenu();
                } else {
                    OpenMenu(ActiveMenu::CoopMain);
                }
            } else if (WasKeyJustPressed(VK_F6)) {
                if (activeMenu_ == ActiveMenu::CharStudio) {
                    CloseMenu();
                } else if (studio.CanOpenStudio(net.IsConnected(), net.IsHost())) {
                    OpenMenu(ActiveMenu::CharStudio);
                }
            } else if (WasKeyJustPressed(VK_F3) && !ctrlDown) {
                ToggleFirstPerson(cfg, net);
            } else if (WasKeyJustPressed(VK_F8)) {
#ifdef GCIV_PLAYTEST
                {
                    std::string down;
                    for (int k = 1; k < 256; ++k) {
                        const auto raw = static_cast<unsigned short>(GetAsyncKeyState(k));
                        if (raw) down += std::to_string(k) + "=" + std::to_string(raw) + " ";
                    }
                    DWORD pid = 0;
                    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
                    GCIV_LOG("Playtest: F8 seen, own window=%d keys down: %s", pid == GetCurrentProcessId() ? 1 : 0, down.c_str());
                }
#endif
                ride.TriggerRideAlong(net, world, nowMs);
            } else if (WasKeyJustPressed(VK_F10)) {
                if (activeMenu_ == ActiveMenu::BugReport) {
                    CloseMenu();
                } else if (shiftDown) {
                    ride.KillSelfForRetry();
                } else {
                    OpenBugReportInput();
                }
            } else if (WasKeyJustPressed(VK_F11)) {
                ride.TeleportToHost(net, world, nowMs);
            } else if (WasKeyJustPressed(VK_F12)) {
                ride.UnfreezePlayer();
            } else if (activeMenu_ == ActiveMenu::None && WasKeyJustPressed('G')) {
                // RageCoopV-style G key: enter nearest free passenger seat on foot
                iv::Ped me = iv::GetLocalPlayerPed();
                if (iv::DoesCharExist(me) && !iv::IsCharInAnyCar(me)) {
                    ride.EnterNearestPassengerSeat(net, world, nowMs);
                }
            } else if (activeMenu_ == ActiveMenu::None && net.IsConnected() &&
                       iv::IsControlJustPressed(0u, iv::INPUT_ENTER)) {
                // Redirect normal Enter Vehicle (F / Enter / Controller Y) into a free
                // passenger seat when beside a teammate-driven vehicle.
                ride.TryEnterTeammateVehicleAsPassenger(net, world, nowMs);
            }
        }

        // If Partner became Host while CharStudio was open, close it cleanly
        if (activeMenu_ == ActiveMenu::CharStudio && net.IsConnected() && net.IsHost()) {
            CloseMenu();
        }

        // 2. Manage game control lock & menu cursor cleanly:
        //    - BugReport / inline text edit: lock player controls so typing doesn't drive/walk.
        //    - F7 / F6 / F9 browsing: keep driving & walking active, show mouse + lock cursor inside window!
        const bool bugTypingNow = activeMenu_ == ActiveMenu::BugReport &&
                                  policy::BugReportInputPolicy::CapturesInput(BugState());
        const bool typingModal = bugTypingNow || (editingField_ >= 0);
        if (typingModal) {
            LockControls();
            ReleaseMenuCursorIfNeeded();
        } else if (activeMenu_ != ActiveMenu::None && activeMenu_ != ActiveMenu::BugReport) {
            ReleaseControlsIfNeeded();
            EngageMenuCursor(focused);
        } else {
            ReleaseControlsIfNeeded();
            ReleaseMenuCursorIfNeeded();
        }

        // 3. Draw Partner Top HUD Pill
        if (cfg.partnerHud && net.IsConnected()) {
            DrawTopHudPill(net, world, theme);
        }

        // 4. Draw & handle active overlay menu
#ifndef GCIV_PAYLOAD_DLL
        if (activeMenu_ == ActiveMenu::Connect) {
            RenderConnectMenu(nowMs, focused, cfg, net, theme);
        } else
#endif
        if (activeMenu_ == ActiveMenu::CoopMain) {
            RenderCoopMainMenu(nowMs, focused, cfg, net, world, ride, studio, theme);
        } else if (activeMenu_ == ActiveMenu::CoopSquad) {
            RenderCoopSquadMenu(nowMs, focused, net, world, ride, theme);
        } else if (activeMenu_ == ActiveMenu::CoopRecovery) {
            RenderCoopRecoveryMenu(nowMs, focused, net, world, ride, theme);
        } else if (activeMenu_ == ActiveMenu::CoopSettings) {
            RenderCoopSettingsMenu(focused, cfg, theme);
        } else if (activeMenu_ == ActiveMenu::CharStudio) {
            RenderCharStudioMenu(nowMs, focused, net, studio, theme);
        } else if (activeMenu_ == ActiveMenu::BugReport) {
            RenderBugReportBox(nowMs, focused, cfg, net, world, theme);
        }

        // 5. Draw visible HUD cursor over open browsing menus (visible even when D3D9/Proton hides OS cursor)
        if (!typingModal && activeMenu_ != ActiveMenu::None && activeMenu_ != ActiveMenu::BugReport && focused) {
            float mx = -1.0f, my = -1.0f;
            if (GetNormalizedMouse(mx, my)) {
                DrawMenuCursor(mx, my, theme);
            }
        }

        // 6. Draw Toast Notification Queue
        DrawToasts(nowMs, theme);
    }

private:
    struct ToastItem {
        std::string text;
        uint32_t    createdMs = 0;
        uint32_t    durationMs = 4200;
    };

    struct MenuRow {
        std::string label;
        std::string value;
        bool        accent   = false;
        bool        disabled = false;
        std::string desc     = "";
    };

    bool ignoredKeyPending_ = false;

    bool IsGameWindowFocused() const {
        HWND fg = GetForegroundWindow();
        if (!fg) return false;
        DWORD fgPid = 0;
        GetWindowThreadProcessId(fg, &fgPid);
        return fgPid == GetCurrentProcessId();
    }

#ifdef GCIV_PLAYTEST
    policy::PlaytestKeyLatch ptKeys_;
    PlaytestFollowKey ptFollow_;
#endif
    bool WasKeyJustPressed(int vk) {
        if (vk < 0 || vk >= 256) return false;
        bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
        bool just = down && !prevKeyDown_[vk];
        prevKeyDown_[vk] = down;
        return just;
    }

    // Refresh all key states without acting on them (used while a cutscene
    // hides the HUD, so held keys do not fire as "just pressed" afterwards).
    void PollAllKeys() {
        for (int k = 0; k < 256; ++k) {
            prevKeyDown_[k] = (GetAsyncKeyState(k) & 0x8000) != 0;
        }
    }

    bool GetNormalizedMouse(float& mx, float& my) const {
        HWND fg = GetForegroundWindow();
        if (!fg) return false;
        POINT pt{};
        RECT rc{};
        if (!GetCursorPos(&pt) || !ScreenToClient(fg, &pt) || !GetClientRect(fg, &rc)) return false;
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0) return false;
        mx = static_cast<float>(pt.x) / static_cast<float>(w);
        my = static_cast<float>(pt.y) / static_cast<float>(h);
        return (mx >= 0.0f && mx <= 1.0f && my >= 0.0f && my <= 1.0f);
    }

    void OpenMenu(ActiveMenu m) {
        activeMenu_   = m;
        selectedIdx_  = 0;
        editingField_ = -1;
    }

    void ToggleMenu(ActiveMenu m) {
        if (activeMenu_ == m) CloseMenu();
        else OpenMenu(m);
    }

    void LockControls() {
        iv::SetPlayerControl(iv::GetPlayerId(), false);
        iv::SetCameraControlsDisabledWithPlayerControls(true);
        controlsLocked_ = true;
    }

    void ReleaseControlsIfNeeded() {
        if (controlsLocked_) {
            iv::SetPlayerControl(iv::GetPlayerId(), true);
            iv::SetCameraControlsDisabledWithPlayerControls(false);
            controlsLocked_ = false;
        }
    }

    void EngageMenuCursor(bool focused) {
        if (!focused) {
            ReleaseMenuCursorIfNeeded();
            return;
        }
        HWND fg = GetForegroundWindow();
        if (fg) {
            RECT rc{};
            if (GetClientRect(fg, &rc)) {
                POINT tl{ rc.left, rc.top };
                POINT br{ rc.right, rc.bottom };
                if (ClientToScreen(fg, &tl) && ClientToScreen(fg, &br)) {
                    RECT clip{ tl.x, tl.y, br.x, br.y };
                    ClipCursor(&clip);
                    cursorClipped_ = true;
                }
            }
        }
        if (!cursorShown_) {
            ShowCursor(TRUE);
            cursorShown_ = true;
        }
    }

    void ReleaseMenuCursorIfNeeded() {
        if (cursorClipped_) {
            ClipCursor(nullptr);
            cursorClipped_ = false;
        }
        if (cursorShown_) {
            ShowCursor(FALSE);
            cursorShown_ = false;
        }
    }

    void DrawMenuCursor(float mx, float my, const EpisodeTheme& theme) {
        // Crisp 2-layer arrow/pointer marker at (mx, my)
        DrawRectTL(mx - 0.0015f, my - 0.0025f, 0.0095f, 0.0145f, 8, 10, 14, 210);
        DrawRectTL(mx, my, 0.0065f, 0.0095f, theme.accent.r, theme.accent.g, theme.accent.b, 255);
        DrawRectTL(mx, my, 0.0025f, 0.0040f, 255, 255, 255, 255);
    }

    // --- Drawing Primitives (Top-Left Rects + Clean Native Text) ---
    void DrawRectTL(float x, float y, float w, float h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        iv::DrawRect(x + w * 0.5f, y + h * 0.5f, w, h, r, g, b, a);
    }

    void DrawTextLeft(float x, float y, float sx, float sy,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t a, const char* text) {
        iv::SetTextFont(0);
        iv::SetTextScale(sx, sy);
        iv::SetTextProportional(true);
        iv::SetTextCentre(false);
        iv::SetTextRightJustify(false);
        iv::SetTextWrap(0.0f, 1.0f);
        iv::SetTextDropshadow(true, 0, 0, 0, a);
        iv::SetTextColour(r, g, b, a);
        iv::DisplayTextWithLiteralString(x, y, "STRING", text);
    }

    void DrawTextCentre(float cx, float y, float sx, float sy,
                        uint8_t r, uint8_t g, uint8_t b, uint8_t a, const char* text) {
        iv::SetTextFont(0);
        iv::SetTextScale(sx, sy);
        iv::SetTextProportional(true);
        iv::SetTextCentre(true);
        iv::SetTextRightJustify(false);
        iv::SetTextWrap(0.0f, 1.0f);
        iv::SetTextDropshadow(true, 0, 0, 0, a);
        iv::SetTextColour(r, g, b, a);
        iv::DisplayTextWithLiteralString(cx, y, "STRING", text);
        iv::SetTextCentre(false);
    }

    void DrawTextRight(float rightX, float y, float sx, float sy,
                       uint8_t r, uint8_t g, uint8_t b, uint8_t a, const char* text) {
        iv::SetTextFont(0);
        iv::SetTextScale(sx, sy);
        iv::SetTextProportional(true);
        iv::SetTextCentre(false);
        iv::SetTextRightJustify(true);
        iv::SetTextWrap(0.0f, rightX);
        iv::SetTextDropshadow(true, 0, 0, 0, a);
        iv::SetTextColour(r, g, b, a);
        // Pass 0.0f as x so available wrap width is [0.0f..rightX] (avoiding forced space-wrapping)
        iv::DisplayTextWithLiteralString(0.0f, y, "STRING", text);
        iv::SetTextRightJustify(false);
        iv::SetTextWrap(0.0f, 1.0f);
    }

    // Generic panel renderer with keyboard & mouse hover/click interaction
    // Returns: action (0=none, 1=enter/click, -1=left, +1=right, 2=close)
    int DrawPanelAndNavigate(bool focused, const char* title, const std::string& subtitle,
                             const std::vector<MenuRow>& rows, const char* footerHint,
                             float panelX, float panelY, float panelW,
                             const EpisodeTheme& theme) {
        const float headerH = 0.056f;
        const float rowH    = 0.032f;
        const float footerH = 0.028f;
        const int   count   = static_cast<int>(rows.size());
        if (count <= 0) return 0;
        selectedIdx_ = std::clamp(selectedIdx_, 0, count - 1);

        int action = 0;

        // Keyboard navigation (when not actively typing text)
        if (focused && editingField_ < 0) {
            if (WasKeyJustPressed(VK_UP)) {
                selectedIdx_ = (selectedIdx_ - 1 + count) % count;
            } else if (WasKeyJustPressed(VK_DOWN)) {
                selectedIdx_ = (selectedIdx_ + 1) % count;
            } else if (WasKeyJustPressed(VK_LEFT)) {
                action = -1;
            } else if (WasKeyJustPressed(VK_RIGHT)) {
                action = 1;
            } else if (WasKeyJustPressed(VK_RETURN)) {
                action = 10;
            } else if (WasKeyJustPressed(VK_ESCAPE) || WasKeyJustPressed(VK_BACK)) {
                return 2;
            }
        }

        // Mouse hover + click
        float mx = -1.0f, my = -1.0f;
        bool lmbClick = focused && WasKeyJustPressed(VK_LBUTTON);
        if (focused && editingField_ < 0 && GetNormalizedMouse(mx, my)) {
            if (mx >= panelX && mx <= panelX + panelW) {
                float rowsTop = panelY + headerH;
                for (int i = 0; i < count; ++i) {
                    float ry = rowsTop + i * rowH;
                    if (my >= ry && my < ry + rowH) {
                        if (mx != lastMouseX_ || my != lastMouseY_) {
                            selectedIdx_ = i;
                        }
                        if (lmbClick) {
                            selectedIdx_ = i;
                            action = 10;
                        }
                        break;
                    }
                }
            }
            lastMouseX_ = mx;
            lastMouseY_ = my;
        }

        // Draw outer panel background + episode accent header bar
        float totalH = headerH + count * rowH + footerH;
        DrawRectTL(panelX, panelY, panelW, totalH, theme.panelBg.r, theme.panelBg.g, theme.panelBg.b, theme.panelBg.a);
        DrawRectTL(panelX, panelY, panelW, 0.004f, theme.accent.r, theme.accent.g, theme.accent.b, theme.accent.a);
        DrawRectTL(panelX, panelY + 0.004f, panelW, headerH - 0.004f, theme.headerBg.r, theme.headerBg.g, theme.headerBg.b, theme.headerBg.a);

        DrawTextLeft(panelX + 0.012f, panelY + 0.010f, 0.28f, 0.42f, theme.accent.r, theme.accent.g, theme.accent.b, theme.accent.a, title);
        char ctr[24] = {};
        std::snprintf(ctr, sizeof(ctr), "%d / %d", selectedIdx_ + 1, count);
        DrawTextRight(panelX + panelW - 0.012f, panelY + 0.036f, 0.17f, 0.26f, theme.accent.r, theme.accent.g, theme.accent.b, 235, ctr);
        DrawTextLeft(panelX + 0.012f, panelY + 0.036f, 0.17f, 0.26f, theme.textMuted.r, theme.textMuted.g, theme.textMuted.b, theme.textMuted.a, subtitle.c_str());

        // Rows
        float ry = panelY + headerH;
        for (int i = 0; i < count; ++i) {
            bool sel = (i == selectedIdx_);
            if (sel) {
                DrawRectTL(panelX + 0.003f, ry + 0.002f, panelW - 0.006f, rowH - 0.004f, theme.rowHighlight.r, theme.rowHighlight.g, theme.rowHighlight.b, theme.rowHighlight.a);
                DrawRectTL(panelX + 0.003f, ry + 0.002f, 0.004f, rowH - 0.004f, theme.accent.r, theme.accent.g, theme.accent.b, theme.accent.a);
            } else if ((i & 1) == 1) {
                DrawRectTL(panelX, ry, panelW, rowH, theme.rowStripe.r, theme.rowStripe.g, theme.rowStripe.b, theme.rowStripe.a);
            }

            uint8_t lr = theme.textPrimary.r, lg = theme.textPrimary.g, lb = theme.textPrimary.b;
            if (rows[i].disabled) {
                if (sel) { lr = 198; lg = 208; lb = 224; }
                else     { lr = 128; lg = 136; lb = 148; }
            } else if (rows[i].accent) {
                lr = theme.accent.r; lg = theme.accent.g; lb = theme.accent.b;
            }

            DrawTextLeft(panelX + 0.014f, ry + 0.006f, 0.21f, 0.32f, lr, lg, lb, 255, rows[i].label.c_str());
            if (!rows[i].value.empty()) {
                uint8_t vr = sel ? 255 : theme.textMuted.r;
                uint8_t vg = sel ? 235 : theme.textMuted.g;
                uint8_t vb = sel ? 140 : theme.textMuted.b;
                if (rows[i].disabled) {
                    if (sel) { vr = 198; vg = 208; vb = 224; }
                    else     { vr = 128; vg = 136; vb = 148; }
                }
                DrawTextRight(panelX + panelW - 0.012f, ry + 0.006f, 0.20f, 0.31f, vr, vg, vb, 255, rows[i].value.c_str());
            }
            ry += rowH;
        }

        // Footer bar
        DrawRectTL(panelX, ry, panelW, footerH, theme.footerBg.r, theme.footerBg.g, theme.footerBg.b, theme.footerBg.a);
        DrawTextLeft(panelX + 0.012f, ry + 0.006f, 0.16f, 0.24f, theme.textMuted.r, theme.textMuted.g, theme.textMuted.b, theme.textMuted.a, footerHint);

        // GTA V LemonUI-style description info box directly below panel
        if (selectedIdx_ >= 0 && selectedIdx_ < count && !rows[selectedIdx_].desc.empty()) {
            float dy = ry + footerH + 0.005f;
            float dh = 0.030f;
            DrawRectTL(panelX, dy, panelW, dh, theme.panelBg.r, theme.panelBg.g, theme.panelBg.b, 220);
            DrawRectTL(panelX, dy, panelW, 0.002f, theme.accent.r, theme.accent.g, theme.accent.b, 200);
            DrawTextLeft(panelX + 0.012f, dy + 0.007f, 0.165f, 0.25f,
                         theme.textPrimary.r, theme.textPrimary.g, theme.textPrimary.b, 235,
                         rows[selectedIdx_].desc.c_str());
        }

        return action;
    }

#ifndef GCIV_PAYLOAD_DLL
    // --- F9 Connect Menu ---
    void RenderConnectMenu(uint32_t nowMs, bool focused, ClientConfig& cfg, NetClient& net,
                           const EpisodeTheme& theme) {
        // Active inline text editing
        if (editingField_ >= 0 && focused) {
            PollTextEditKeys(cfg);
        }

        std::string ipDisp   = (editingField_ == 0) ? (editBuf_ + "_") : cfg.serverIp;
        std::string portDisp = (editingField_ == 1) ? (editBuf_ + "_") : std::to_string(cfg.serverPort);
        std::string userDisp = (editingField_ == 2) ? (editBuf_ + "_") : cfg.username;

        std::string statusLine = net.GetStatusText();
        if (net.IsConnected()) {
            char buf[96] = {};
            std::snprintf(buf, sizeof(buf), "%s | Ping: %ums | ID #%u",
                          net.IsHost() ? "HOST" : "PARTNER",
                          static_cast<unsigned>(net.GetPingMs()),
                          static_cast<unsigned>(net.GetLocalPlayerId()));
            statusLine = buf;
        }

        std::vector<MenuRow> rows = {
            { "Server IP / Host",   ipDisp,                                        false, false },
            { "Server Port",        portDisp,                                      false, false },
            { "Username",           userDisp,                                      false, false },
            { "Auto-Connect",       cfg.autoConnect ? "ON" : "OFF",                false, false },
            { net.IsConnected() || net.IsConnecting() ? "Disconnect" : "Connect to Server",
              net.IsConnected() ? "[ONLINE]" : (net.IsConnecting() ? "[...]" : "[ENTER]"),
              true, false },
            { "Save Config",        "GrandCoopIV.ini",                             false, false },
            { "Close Menu",         "[F9 / ESC]",                                  false, false },
        };

        const char* hint = (editingField_ >= 0)
            ? "Type value | ENTER: Save | ESC: Cancel"
            : "UP/DOWN: Select | ENTER: Edit/Run | F9: Close";

        int act = DrawPanelAndNavigate(focused, "GRAND COOP IV - CONNECT", statusLine, rows, hint, 0.04f, 0.14f, 0.33f, theme);
        if (act == 2) { CloseMenu(); return; }

        if (act == 10) {
            switch (selectedIdx_) {
                case 0: BeginTextEdit(0, cfg.serverIp); break;
                case 1: BeginTextEdit(1, std::to_string(cfg.serverPort)); break;
                case 2: BeginTextEdit(2, cfg.username); break;
                case 3:
                    cfg.autoConnect = !cfg.autoConnect;
                    cfg.Save();
                    break;
                case 4:
                    if (net.IsConnected() || net.IsConnecting()) {
                        net.Disconnect(true);
                        PushToast("Disconnected from server.");
                    } else {
                        cfg.Save();
                        uint8_t ep = static_cast<uint8_t>(IVHooks::Instance().GetCurrentEpisodeMemory());
                        if (net.Connect(cfg.serverIp, cfg.serverPort, cfg.username, ep)) {
                            PushToast("Connecting to " + cfg.serverIp + ":" + std::to_string(cfg.serverPort) + "...");
                        } else {
                            PushToast(net.GetStatusText());
                        }
                    }
                    break;
                case 5:
                    cfg.Save();
                    PushToast("Saved GrandCoopIV.ini");
                    break;
                case 6:
                    CloseMenu();
                    break;
                default: break;
            }
        } else if ((act == -1 || act == 1) && selectedIdx_ == 3) {
            cfg.autoConnect = !cfg.autoConnect;
            cfg.Save();
        }
        (void)nowMs;
    }
#endif // !GCIV_PAYLOAD_DLL

    // --- F7 Grand Coop IV Main Menu (mirrors Grand Coop V structure) ---
    void RenderCoopMainMenu(uint32_t nowMs, bool focused, ClientConfig& cfg, NetClient& net,
                            WorldSync& world, PartnerRide& ride, CharStudio& studio,
                            const EpisodeTheme& theme) {
        bool conn   = net.IsConnected();
        bool isHost = net.IsHost();

        char sub[96] = {};
        if (conn) {
            std::snprintf(sub, sizeof(sub), "%s | %u Players | %ums",
                          isHost ? "MISSION HOST" : "CO-OP PARTNER",
                          static_cast<unsigned>(world.GetRemotePlayers().size() + 1),
                          static_cast<unsigned>(net.GetPingMs()));
        } else {
            std::snprintf(sub, sizeof(sub), "Offline - Press F9 to Connect");
        }

        std::vector<MenuRow> rows = {
            { "Co-op Ride / Wingman",   "F8",  true,  !conn || isHost,
              "Hops into Host's free seat or spawns a synced Wingman ride." },
            { "Enter Passenger Seat",   "G",   false, false,
              "Walks into nearest open passenger seat without stealing driver." },
            { isHost ? "Teleport To Partner" : "Teleport To Host", "F11", false, !conn,
              "Warps directly to your teammate (or into their vehicle)." },
            { "Character Studio",       isHost ? "Partners Only" : "F6", false, conn && isHost,
              "Customize your own MP character & outfits (Partners only)." },
            { isHost ? "Pass Host To Next Player" : "Claim Host Role (Use My Save)",
              conn ? "" : "Offline",    false, !conn,
              "Switch Mission Host live without reconnecting." },
            { "Swap Driver / Passenger Seats", "", false, false,
              "Moves driver into passenger seat so teammate can drive." },
            { "Unfreeze Player / Car / Camera", "F12", false, false,
              "Fixes stuck controls, locked doors, or black screens." },
            { "First-Person View",      cfg.firstPerson ? "ON [F3]" : "OFF [F3]", false, false,
              "Toggle built-in first-person head camera (remembers last choice)." },
            { "Squad & Mission Tools",  ">>>", true,  false,
              "Summon players, warp to objective, pull nearest vehicle." },
            { "Recovery & Tools",       ">>>", true,  false,
              "Heal, clear wanted, repair car, bug report, retry mission." },
            { "Co-op Settings",         ">>>", true,  false,
              "Clean world, cutscene/dialogue sync, HUD, auto-follow." },
            { "Connection Menu",        "F9",  false, false,
              "Server IP, port, username & live auto-updater." },
        };

        int act = DrawPanelAndNavigate(focused, "GRAND COOP IV", sub, rows,
                                       "UP/DOWN: Select | ENTER: Open/Run | F7/ESC: Close",
                                       0.04f, 0.12f, 0.34f, theme);
        if (act == 2) { CloseMenu(); return; }

        if (act == 10 || act == 1 || (act == -1 && selectedIdx_ == 7)) {
            bool rightOnly = (act == 1);
            switch (selectedIdx_) {
                case 0:
                    if (!rightOnly) { CloseMenu(); ride.TriggerRideAlong(net, world, nowMs); }
                    break;
                case 1:
                    if (!rightOnly) { CloseMenu(); ride.EnterNearestPassengerSeat(net, world, nowMs); }
                    break;
                case 2:
                    if (!rightOnly) { CloseMenu(); ride.TeleportToHost(net, world, nowMs); }
                    break;
                case 3:
                    if (!rightOnly && studio.CanOpenStudio(conn, isHost)) {
                        OpenMenu(ActiveMenu::CharStudio);
                    }
                    break;
                case 4:
                    if (!rightOnly && conn) {
                        HostSwapReqPayload req{};
                        req.mode = isHost ? 1 : 0;
                        net.SendReliable(MsgType::HostSwapReq, req);
                        PushToast(isHost ? "Passing Mission Host role..." : "Claiming Mission Host role...");
                    }
                    break;
                case 5:
                    if (!rightOnly) { CloseMenu(); ride.SwapDriverPassengerSeats(net, world, nowMs); }
                    break;
                case 6:
                    if (!rightOnly) { CloseMenu(); ride.UnfreezePlayer(); }
                    break;
                case 7:
                    ToggleFirstPerson(cfg, net);
                    break;
                case 8:
                    OpenMenu(ActiveMenu::CoopSquad);
                    break;
                case 9:
                    OpenMenu(ActiveMenu::CoopRecovery);
                    break;
                case 10:
                    OpenMenu(ActiveMenu::CoopSettings);
                    break;
                case 11:
                    if (!rightOnly) {
#ifdef GCIV_PAYLOAD_DLL
                        CloseMenu();
                        if (openConnectMenuFn_) openConnectMenuFn_();
#else
                        OpenMenu(ActiveMenu::Connect);
#endif
                    }
                    break;
                default: break;
            }
        }
    }

    void ToggleFirstPerson(ClientConfig& cfg, const NetClient& net) {
        cfg.firstPerson = !cfg.firstPerson;
        cfg.Save();
        if (cfg.firstPerson) {
            PushToast(net.IsConnected() ? "First-person view: ON"
                                        : "First-person view: ON (active when connected)");
        } else {
            PushToast("First-person view: OFF");
        }
    }

    // --- F7 -> Squad & Mission Tools Submenu ---
    void RenderCoopSquadMenu(uint32_t nowMs, bool focused, NetClient& net,
                             WorldSync& world, PartnerRide& ride, const EpisodeTheme& theme) {
        const bool conn = net.IsConnected();
        std::vector<MenuRow> rows = {
            { "Summon All Players To Me", conn ? "" : "Offline", false, !conn,
              "Pulls all connected teammates straight to your location." },
            { "Warp To Mission Objective", "", false, false,
              "Teleports you (and your car with passengers) to the active mission objective." },
            { "Pull Nearest Vehicle",     "", false, false,
              "Brings the closest vehicle in front of you, repaired & unlocked." },
            { "<<< Back to Main Menu",    "ESC", true, false, "" },
        };

        int act = DrawPanelAndNavigate(focused, "SQUAD & MISSION TOOLS", "Grand Coop IV", rows,
                                       "ENTER: Run | BACKSPACE/ESC: Back",
                                       0.04f, 0.12f, 0.34f, theme);
        if (act == 2 || act == -1) { OpenMenu(ActiveMenu::CoopMain); return; }
        if (act == 10) {
            switch (selectedIdx_) {
                case 0: CloseMenu(); ride.SummonAllPlayers(net, world); break;
                case 1: CloseMenu(); ride.WarpToMissionObjective(world, net.IsHost(), nowMs); break;
                case 2: CloseMenu(); ride.PullNearestMissionVehicle(); break;
                case 3: OpenMenu(ActiveMenu::CoopMain); break;
                default: break;
            }
        }
    }

    // --- F7 -> Recovery & Tools Submenu ---
    void RenderCoopRecoveryMenu(uint32_t nowMs, bool focused, NetClient& net,
                                WorldSync& world, PartnerRide& ride, const EpisodeTheme& theme) {
        const bool conn   = net.IsConnected();
        const bool isHost = net.IsHost();
        std::vector<MenuRow> rows = {
            { isHost ? "Heal + Full Armor (All Players)" : "Heal + Full Armor (Self)", "", false, false,
              "Restores 100% health and full armor." },
            { isHost ? "Clear Wanted Level (All Players)" : "Clear Wanted Level (Self)", "", false, !conn,
              "Removes police stars for everyone in the session." },
            { "Repair & Flip Current Vehicle", "", false, false,
              "Fixes engine/body damage, uprights car, and unlocks doors." },
            { "Send Bug Report",          "F10", false, false,
              "Type what went wrong and send live sync telemetry." },
            { "Kill Self (Retry Mission)","Shift+F10", false, false,
              "Triggers Mission Failed so you can quickly retry a stuck stage." },
            { "<<< Back to Main Menu",    "ESC", true, false, "" },
        };

        int act = DrawPanelAndNavigate(focused, "RECOVERY & TOOLS", "Grand Coop IV", rows,
                                       "ENTER: Run | BACKSPACE/ESC: Back",
                                       0.04f, 0.12f, 0.34f, theme);
        if (act == 2 || act == -1) { OpenMenu(ActiveMenu::CoopMain); return; }
        if (act == 10) {
            switch (selectedIdx_) {
                case 0: CloseMenu(); ride.HealAndArmor(net); break;
                case 1:
                    if (conn) {
                        CloseMenu();
                        world.ClearWantedAll(net, nowMs);
                        PushToast("Cleared wanted level for all players");
                    }
                    break;
                case 2: CloseMenu(); ride.RepairAndFlipVehicle(); break;
                case 3: OpenBugReportInput(); break;
                case 4: CloseMenu(); ride.KillSelfForRetry(); break;
                case 5: OpenMenu(ActiveMenu::CoopMain); break;
                default: break;
            }
        }
    }

    // --- F7 -> Co-op Settings Submenu ---
    void RenderCoopSettingsMenu(bool focused, ClientConfig& cfg, const EpisodeTheme& theme) {
        std::vector<MenuRow> rows = {
            { "Clean World (Partners)",   cfg.cleanWorld ? "ON" : "OFF",     false, false,
              "Suppresses duplicate local traffic/peds on Partner near Host." },
            { "Dialogue & Cutscene Sync", cfg.cutsceneSync ? "ON" : "OFF",   false, false,
              "Replays Host story cutscenes & scripted dialogue on Partner." },
            { "Co-op Top HUD Pill",       cfg.partnerHud ? "ON" : "OFF",     false, false,
              "Shows compact co-op status & Host health bar at top of screen." },
            { "Auto-Follow Host",         cfg.autoFollowHost ? "ON" : "OFF", false, false,
              "Auto-regroups Partner when Host warps far away." },
            { "<<< Back to Main Menu",    "ESC", true, false, "" },
        };

        int act = DrawPanelAndNavigate(focused, "CO-OP SETTINGS", "Grand Coop IV", rows,
                                       "LEFT/RIGHT/ENTER: Toggle | BACKSPACE/ESC: Back",
                                       0.04f, 0.12f, 0.34f, theme);
        if (act == 2) { OpenMenu(ActiveMenu::CoopMain); return; }
        if (act == 10 || act == -1 || act == 1) {
            switch (selectedIdx_) {
                case 0: cfg.cleanWorld     = !cfg.cleanWorld;     cfg.Save(); break;
                case 1: cfg.cutsceneSync   = !cfg.cutsceneSync;   cfg.Save(); break;
                case 2: cfg.partnerHud     = !cfg.partnerHud;     cfg.Save(); break;
                case 3: cfg.autoFollowHost = !cfg.autoFollowHost; cfg.Save(); break;
                case 4: if (act == 10 || act == -1) OpenMenu(ActiveMenu::CoopMain); break;
                default: break;
            }
        }
    }

    // --- F6 Partner Character Studio UI ---
    void RenderCharStudioMenu(uint32_t nowMs, bool focused, NetClient& net, CharStudio& studio,
                              const EpisodeTheme& theme) {
        const auto& prof = studio.GetLocalProfile();
        const CharPreset* presets = (prof.gender == 1) ? kFemalePresets : kMalePresets;

        char compVal[48] = {};
        std::snprintf(compVal, sizeof(compVal), "< %s: D%u / T%u >",
                      kComponentNames[selectedComp_],
                      static_cast<unsigned>(prof.compDraw[selectedComp_]),
                      static_cast<unsigned>(prof.compTex[selectedComp_]));

        char propVal[48] = {};
        if (prof.propDraw[selectedProp_] < 0) {
            std::snprintf(propVal, sizeof(propVal), "< %s: None >", kPropNames[selectedProp_]);
        } else {
            std::snprintf(propVal, sizeof(propVal), "< %s: #%d >",
                          kPropNames[selectedProp_], static_cast<int>(prof.propDraw[selectedProp_]));
        }

        std::vector<MenuRow> rows = {
            { "Character Mode",     prof.enabled ? "Custom MP" : "Story Protagonist", false, false },
            { "Gender",             prof.gender == 1 ? "< Female >" : "< Male >",     false, false },
            { "Liberty City Preset",std::string("< ") + presets[selectedPreset_].name + " >", false, false },
            { "Component Slot",     std::string("< ") + kComponentNames[selectedComp_] + " >", false, false },
            { "Component Drawable", compVal,                                          false, false },
            { "Component Texture",  std::string("< Tex ") + std::to_string(prof.compTex[selectedComp_]) + " >", false, false },
            { "Prop Slot",          std::string("< ") + kPropNames[selectedProp_] + " >", false, false },
            { "Prop Variation",     propVal,                                          false, false },
            { "Randomize Outfit",   "[ENTER]",                                        false, false },
            { "Save & Sync Profile","[ENTER]",                                        true,  false },
            { "Close Studio",       "[F6 / ESC]",                                     false, false },
        };

        int act = DrawPanelAndNavigate(focused, "PARTNER CHARACTER STUDIO",
                                       "Partners Only | Saved per username on server",
                                       rows,
                                       "LEFT/RIGHT: Change | ENTER: Apply/Save | F6: Close",
                                       0.04f, 0.12f, 0.36f, theme);
        if (act == 2) { CloseMenu(); return; }

        int dir = (act == -1) ? -1 : ((act == 1 || act == 10) ? 1 : 0);
        if (dir == 0) return;

        switch (selectedIdx_) {
            case 0:
                if (prof.enabled) studio.SetUseStoryProtagonist();
                else studio.SetGender(prof.gender);
                break;
            case 1:
                studio.SetGender(prof.gender == 0 ? 1 : 0);
                break;
            case 2:
                selectedPreset_ = (selectedPreset_ + dir + 5) % 5;
                studio.ApplyPreset(selectedPreset_);
                break;
            case 3:
                selectedComp_ = (selectedComp_ + dir + 11) % 11;
                break;
            case 4:
                studio.StepComponentDrawable(selectedComp_, dir);
                break;
            case 5:
                studio.StepComponentTexture(selectedComp_, dir);
                break;
            case 6:
                selectedProp_ = (selectedProp_ + dir + 3) % 3;
                break;
            case 7:
                studio.StepProp(selectedProp_, dir);
                break;
            case 8:
                if (act == 10) studio.Randomize();
                break;
            case 9:
                if (act == 10) studio.SaveAndSync(net);
                break;
            case 10:
                if (act == 10) CloseMenu();
                break;
            default: break;
        }
        (void)nowMs;
    }

    // --- Partner Top HUD Pill ---
    void DrawTopHudPill(const NetClient& net, const WorldSync& world, const EpisodeTheme& theme) {
        const bool isHost = net.IsHost();
        const float pillW = isHost ? 0.34f : 0.44f;
        const float pillH = 0.032f;
        const float pillX = 0.5f - pillW * 0.5f;
        const float pillY = 0.012f;

        DrawRectTL(pillX, pillY, pillW, pillH, theme.panelBg.r, theme.panelBg.g, theme.panelBg.b, theme.panelBg.a);
        if (isHost) {
            DrawRectTL(pillX, pillY, pillW, 0.003f, theme.accent.r, theme.accent.g, theme.accent.b, theme.accent.a);
            unsigned playerCount = static_cast<unsigned>(world.GetRemotePlayers().size() + 1);
            char line[128] = {};
            std::snprintf(line, sizeof(line), "HOST  |  %u %s  |  %ums  |  [F7] Menu",
                          playerCount,
                          playerCount == 1 ? "Player" : "Players",
                          static_cast<unsigned>(net.GetPingMs()));
            DrawTextCentre(0.5f, pillY + 0.007f, 0.19f, 0.29f, theme.accent.r, theme.accent.g, theme.accent.b, theme.accent.a, line);
            return;
        }

        // Partner pill: Host HP/Armor mini-bars + Mission Hint + [F8] Ride
        DrawRectTL(pillX, pillY, pillW, 0.003f, theme.partner.r, theme.partner.g, theme.partner.b, theme.partner.a);

        const RemotePlayer* host = world.GetHostRemotePlayer();
        int hpPct = 100, armPct = 0;
        std::string hostName = "Host";
        if (host) {
            hostName = host->username.substr(0, 12);
            if (host->hasState) {
                int rawHp = static_cast<int>(host->state.health);
                if (host->state.flags & PF_DEAD) hpPct = 0;
                else hpPct = (rawHp > 100) ? std::clamp(rawHp - 100, 0, 100) : std::clamp(rawHp, 0, 100);
                armPct = std::clamp(static_cast<int>(host->state.armor), 0, 100);
            }
        }

        std::string hint = "Free Roam";
        if (world.HasWorldState() && world.GetLastWorldState().missionHint[0] != '\0') {
            char hbuf[49] = {};
            std::memcpy(hbuf, world.GetLastWorldState().missionHint, 48);
            hint = hbuf;
        }

        DrawTextLeft(pillX + 0.010f, pillY + 0.007f, 0.18f, 0.27f, theme.partner.r, theme.partner.g, theme.partner.b, theme.partner.a, hostName.c_str());

        // Host HP bar (success green) & Armor bar (partner accent)
        float barX = pillX + 0.082f;
        float barW = 0.068f;
        DrawRectTL(barX, pillY + 0.009f, barW, 0.006f, theme.barTrack.r, theme.barTrack.g, theme.barTrack.b, theme.barTrack.a);
        DrawRectTL(barX, pillY + 0.009f, barW * (hpPct / 100.0f), 0.006f, theme.success.r, theme.success.g, theme.success.b, theme.success.a);
        DrawRectTL(barX, pillY + 0.018f, barW, 0.005f, theme.barTrack.r, theme.barTrack.g, theme.barTrack.b, theme.barTrack.a);
        DrawRectTL(barX, pillY + 0.018f, barW * (armPct / 100.0f), 0.005f, theme.partner.r, theme.partner.g, theme.partner.b, theme.partner.a);

        char mid[96] = {};
        std::snprintf(mid, sizeof(mid), "%s  |  %ums", hint.c_str(), static_cast<unsigned>(net.GetPingMs()));
        DrawTextLeft(barX + barW + 0.012f, pillY + 0.007f, 0.17f, 0.27f, theme.textPrimary.r, theme.textPrimary.g, theme.textPrimary.b, theme.textPrimary.a, mid);

        DrawTextRight(pillX + pillW - 0.010f, pillY + 0.007f, 0.17f, 0.27f, theme.accent.r, theme.accent.g, theme.accent.b, theme.accent.a, "[G] Seat | [F8] Ride");
    }

    // --- Toast Notification Stack ---
    void DrawToasts(uint32_t nowMs, const EpisodeTheme& theme) {
        while (!toasts_.empty()) {
            const auto& front = toasts_.front();
            // Guard against unsigned wraparound when toast was created later in the same tick
            if (nowMs >= front.createdMs && (nowMs - front.createdMs >= front.durationMs)) {
                toasts_.pop_front();
            } else {
                break;
            }
        }
        if (toasts_.empty()) return;

        float ty = 0.060f;
        for (const auto& t : toasts_) {
            uint32_t age = (nowMs >= t.createdMs) ? (nowMs - t.createdMs) : 0;
            uint8_t alpha = 230;
            if (age > t.durationMs - 600) {
                float rem = static_cast<float>(t.durationMs - age) / 600.0f;
                alpha = static_cast<uint8_t>(Math::Clamp(rem, 0.0f, 1.0f) * 230.0f);
            }
            float w = Math::Clamp(0.026f + static_cast<float>(t.text.size()) * 0.0056f, 0.18f, 0.48f);
            float x = 0.98f - w;
            DrawRectTL(x, ty, w, 0.028f, theme.panelBg.r, theme.panelBg.g, theme.panelBg.b, alpha);
            DrawRectTL(x, ty, 0.004f, 0.028f, theme.accent.r, theme.accent.g, theme.accent.b, alpha);
            DrawTextLeft(x + 0.010f, ty + 0.005f, 0.18f, 0.27f, theme.textPrimary.r, theme.textPrimary.g, theme.textPrimary.b, alpha, t.text.c_str());
            ty += 0.032f;
        }
    }

#ifndef GCIV_PAYLOAD_DLL
    // --- Inline Text Field Editing (F9 Connect Menu) ---
    void BeginTextEdit(int fieldIdx, const std::string& initial) {
        editingField_ = fieldIdx;
        editBuf_      = initial;
        // Snapshot current key states so opening Enter isn't re-consumed
        for (int k = 0; k < 256; ++k) {
            prevKeyDown_[k] = (GetAsyncKeyState(k) & 0x8000) != 0;
        }
    }

    void PollTextEditKeys(ClientConfig& cfg) {
        if (WasKeyJustPressed(VK_ESCAPE)) {
            editingField_ = -1;
            return;
        }
        if (WasKeyJustPressed(VK_RETURN)) {
            if (editingField_ == 0 && !editBuf_.empty()) {
                cfg.serverIp = ClientConfig::Trim(editBuf_).substr(0, 63);
            } else if (editingField_ == 1) {
                int p = std::atoi(editBuf_.c_str());
                if (p >= 1 && p <= 65535) cfg.serverPort = static_cast<uint16_t>(p);
            } else if (editingField_ == 2) {
                cfg.username = ClientConfig::SanitizeUsername(editBuf_);
            }
            cfg.Save();
            editingField_ = -1;
            return;
        }
        if (WasKeyJustPressed(VK_BACK)) {
            if (!editBuf_.empty()) editBuf_.pop_back();
            return;
        }

        bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        size_t maxLen = (editingField_ == 1) ? 5 : ((editingField_ == 2) ? 24 : 48);

        // Digits 0..9 + numpad
        for (int d = 0; d <= 9; ++d) {
            if (WasKeyJustPressed('0' + d) || WasKeyJustPressed(VK_NUMPAD0 + d)) {
                if (editBuf_.size() < maxLen) editBuf_.push_back(static_cast<char>('0' + d));
            }
        }
        if (editingField_ == 1) return; // Port is digits only

        // Letters A..Z
        for (int c = 'A'; c <= 'Z'; ++c) {
            if (WasKeyJustPressed(c)) {
                if (editBuf_.size() < maxLen) {
                    editBuf_.push_back(static_cast<char>(shift ? c : (c + 32)));
                }
            }
        }
        // Common hostname / username punctuation
        if (WasKeyJustPressed(VK_OEM_PERIOD) || WasKeyJustPressed(VK_DECIMAL)) {
            if (editBuf_.size() < maxLen) editBuf_.push_back('.');
        }
        if (WasKeyJustPressed(VK_OEM_MINUS)) {
            if (editBuf_.size() < maxLen) editBuf_.push_back(shift ? '_' : '-');
        }
        if (editingField_ == 2 && WasKeyJustPressed(VK_SPACE)) {
            if (editBuf_.size() < maxLen) editBuf_.push_back(' ');
        }
    }
#endif // !GCIV_PAYLOAD_DLL

    policy::BugReportInputPolicy::State BugState() const {
        return bugTyping_ ? policy::BugReportInputPolicy::State::Typing
                          : policy::BugReportInputPolicy::State::Idle;
    }

    // Opens idle: no key capture, no control lock. Enter starts typing; F10 / Escape close.
    void OpenBugReportInput() {
        activeMenu_   = ActiveMenu::BugReport;
        editingField_ = -1;
        bugNoteBuf_.clear();
        bugTyping_    = false;
        bugOpenedMs_  = GetTickCount();
        PollAllKeys();
    }

    void RenderBugReportBox(uint32_t nowMs, bool focused, ClientConfig& cfg,
                            NetClient& net, WorldSync& world, const EpisodeTheme& theme) {
        using BP = policy::BugReportInputPolicy;
        if (BP::IdleExpired(BugState(), bugOpenedMs_, GetTickCount())) {
            CloseMenu();
            return;
        }
        if (focused) {
            BP::Keys keys;
            keys.f10    = WasKeyJustPressed(VK_F10);
            keys.escape = WasKeyJustPressed(VK_ESCAPE);
            keys.enter  = WasKeyJustPressed(VK_RETURN);
            switch (BP::OnKeys(BugState(), keys)) {
                case BP::Action::Close:
                    CloseMenu();
                    return;
                case BP::Action::BeginTyping:
                    bugTyping_ = true;
                    PollAllKeys(); // the Enter that opened the field must not type or send
                    break;
                case BP::Action::Send: {
                    std::string note = bugNoteBuf_;
                    CloseMenu();
                    world.DumpBugReport(net, cfg, nowMs, note);
                    return;
                }
                case BP::Action::None: break;
            }
        }
        if (focused && bugTyping_) {
            if (WasKeyJustPressed(VK_BACK)) {
                if (!bugNoteBuf_.empty()) bugNoteBuf_.pop_back();
            } else {
                bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
                constexpr size_t kMaxNote = 160;
                for (int c = 'A'; c <= 'Z'; ++c) {
                    if (WasKeyJustPressed(c) && bugNoteBuf_.size() < kMaxNote) {
                        bugNoteBuf_.push_back(static_cast<char>(shift ? c : (c + 32)));
                    }
                }
                static constexpr char kShiftDigits[10] = { ')', '!', '@', '#', '$', '%', '^', '&', '*', '(' };
                for (int d = 0; d <= 9; ++d) {
                    if (WasKeyJustPressed('0' + d) && bugNoteBuf_.size() < kMaxNote) {
                        bugNoteBuf_.push_back(shift ? kShiftDigits[d] : static_cast<char>('0' + d));
                    } else if (WasKeyJustPressed(VK_NUMPAD0 + d) && bugNoteBuf_.size() < kMaxNote) {
                        bugNoteBuf_.push_back(static_cast<char>('0' + d));
                    }
                }
                if (WasKeyJustPressed(VK_SPACE) && bugNoteBuf_.size() < kMaxNote) bugNoteBuf_.push_back(' ');
                if ((WasKeyJustPressed(VK_OEM_PERIOD) || WasKeyJustPressed(VK_DECIMAL)) && bugNoteBuf_.size() < kMaxNote)
                    bugNoteBuf_.push_back(shift ? '>' : '.');
                if (WasKeyJustPressed(VK_OEM_COMMA) && bugNoteBuf_.size() < kMaxNote)
                    bugNoteBuf_.push_back(shift ? '<' : ',');
                if (WasKeyJustPressed(VK_OEM_MINUS) && bugNoteBuf_.size() < kMaxNote)
                    bugNoteBuf_.push_back(shift ? '_' : '-');
                if (WasKeyJustPressed(VK_OEM_2) && bugNoteBuf_.size() < kMaxNote)
                    bugNoteBuf_.push_back(shift ? '?' : '/');
                if (WasKeyJustPressed(VK_OEM_1) && bugNoteBuf_.size() < kMaxNote)
                    bugNoteBuf_.push_back(shift ? ':' : ';');
                if (WasKeyJustPressed(VK_OEM_7) && bugNoteBuf_.size() < kMaxNote)
                    bugNoteBuf_.push_back(shift ? '"' : '\'');
            }
        }

        const float boxW = 0.56f;
        const float boxX = 0.5f - boxW * 0.5f;
        const float boxY = 0.34f;
        const float boxH = 0.145f;
        DrawRectTL(boxX, boxY, boxW, boxH, theme.panelBg.r, theme.panelBg.g, theme.panelBg.b, 245);
        DrawRectTL(boxX, boxY, boxW, 0.004f, theme.accent.r, theme.accent.g, theme.accent.b, 255);
        DrawRectTL(boxX, boxY + 0.004f, boxW, 0.036f, theme.headerBg.r, theme.headerBg.g, theme.headerBg.b, 250);
        DrawTextLeft(boxX + 0.012f, boxY + 0.010f, 0.24f, 0.36f,
                     theme.accent.r, theme.accent.g, theme.accent.b, 255, "GRAND COOP IV - BUG REPORT [F10]");

        // Input box
        DrawRectTL(boxX + 0.012f, boxY + 0.048f, boxW - 0.024f, 0.058f, 16, 20, 28, 250);
        std::string disp = bugNoteBuf_.empty() ? (bugTyping_ ? "_" : "Press ENTER to type a note...")
                                               : (bugNoteBuf_ + (bugTyping_ ? "_" : ""));
        uint8_t tr = bugNoteBuf_.empty() ? theme.textMuted.r : theme.textPrimary.r;
        uint8_t tg = bugNoteBuf_.empty() ? theme.textMuted.g : theme.textPrimary.g;
        uint8_t tb = bugNoteBuf_.empty() ? theme.textMuted.b : theme.textPrimary.b;
        std::string line1 = disp.substr(0, 74);
        std::string line2 = (disp.size() > 74) ? disp.substr(74, 74) : "";
        DrawTextLeft(boxX + 0.018f, boxY + 0.054f, 0.20f, 0.30f, tr, tg, tb, 255, line1.c_str());
        if (!line2.empty()) {
            DrawTextLeft(boxX + 0.018f, boxY + 0.078f, 0.20f, 0.30f, tr, tg, tb, 255, line2.c_str());
        }

        DrawRectTL(boxX, boxY + boxH - 0.028f, boxW, 0.028f, theme.footerBg.r, theme.footerBg.g, theme.footerBg.b, 250);
        DrawTextLeft(boxX + 0.012f, boxY + boxH - 0.023f, 0.17f, 0.25f,
                     theme.textMuted.r, theme.textMuted.g, theme.textMuted.b, 255,
                     bugTyping_ ? "ENTER: Send report + live snapshot  |  F10: Cancel"
                                : "ENTER: Type a note  |  F10: Close");
    }

    ActiveMenu            activeMenu_     = ActiveMenu::None;
    int                   selectedIdx_    = 0;
    bool                  controlsLocked_ = false;
    bool                  cursorClipped_  = false;
    bool                  cursorShown_    = false;
    bool                  prevKeyDown_[256]{};
    float                 lastMouseX_     = -1.0f;
    float                 lastMouseY_     = -1.0f;

    int                   editingField_   = -1;
    std::string           editBuf_;
    std::string           bugNoteBuf_;
    bool                  bugTyping_      = false;
    uint32_t              bugOpenedMs_    = 0;

    int                   selectedPreset_ = 0;
    int                   selectedComp_   = 0;
    int                   selectedProp_   = 0;

    std::deque<ToastItem> toasts_;
    OpenConnectMenuFn     openConnectMenuFn_;
};

} // namespace gciv
