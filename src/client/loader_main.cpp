#include "iv_hooks.hpp"
#include "ce_remote_pad.hpp"
#include "iv_natives.hpp"
#include "config.hpp"
#include "reload_handoff.hpp"
#include "client_file_io.hpp"
#include "../shared/loader_update.hpp"
#include "ui_theme.hpp"
#include "../shared/protocol.hpp"
#include "../shared/loader_api.hpp"
#include "../shared/manifest_attempts.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace gciv {

// Increase for each new loader release. Unmarked 1.0.10/11 loaders are revision 0.
extern "C" __declspec(dllexport) const update::LoaderStamp GCIV_LoaderStamp
    __attribute__((section(".gciv"))) = {{'G','C','I','V','A','S','I','1'}, 3, LOADER_ABI_VERSION};


namespace {

inline float ClampF(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline std::string FormatHashHex16(uint64_t h) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<size_t>(i)] = kHex[h & 0xFu];
        h >>= 4;
    }
    return out;
}

inline bool WriteFileBytes(const std::string& path, const uint8_t* data, size_t len) {
    std::string tmpPath = path + ".tmp";
    FILE* fp = std::fopen(tmpPath.c_str(), "wb");
    if (fp) {
        bool ok = (std::fwrite(data, 1, len, fp) == len) && (std::fflush(fp) == 0);
        std::fclose(fp);
        if (ok && MoveFileExA(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        DeleteFileA(tmpPath.c_str());
    }
    FILE* direct = std::fopen(path.c_str(), "wb");
    if (!direct) return false;
    bool ok = (std::fwrite(data, 1, len, direct) == len) && (std::fflush(direct) == 0);
    std::fclose(direct);
    return ok;
}

} // namespace

enum class UpdateState : uint8_t {
    Idle             = 0,
    CheckingManifest = 1,
    Downloading      = 2,
    ReadyToHotSwap   = 3,
};

class LoaderApp {
public:
    static LoaderApp& Instance() {
        static LoaderApp inst;
        return inst;
    }

    void InitializeOnThread(HMODULE hMod) {
        Logger::Instance().Init(hMod);
        GCIV_LOG("Grand Coop IV Loader version %u initializing (GTA IV CE, ABI v%u)...",
                 static_cast<unsigned>(GCIV_LoaderStamp.version),
                 static_cast<unsigned>(LOADER_ABI_VERSION));

        cfg_.Load();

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
            GCIV_LOG("ERROR: Failed to resolve GTA IV 1.2.0.59 patterns; loader inactive.");
            return;
        }

        if (!IVHooks::Instance().InstallGameProcessHook(&LoaderApp::OnGameTickStatic)) {
            GCIV_LOG("ERROR: Failed to install CGameProcess hook.");
            return;
        }
        IVHooks::Instance().InstallCrashLogger();

        // The previous ASI stayed mapped until the last GTA IV process exited.
        const auto backup = Logger::Instance().GetAsiDir() + "GrandCoopIV.asi.old";
        update::Bytes previous;
        if (ReadFileBytes(backup, previous, update::MaxLoaderBytes) &&
            update::LoaderVersion(previous).value_or(UINT32_MAX) < GCIV_LoaderStamp.version &&
            !DeleteFileA(backup.c_str())) {
            GCIV_LOG("Loader: Cannot remove previous ASI (error %lu)", GetLastError());
        }
        GCIV_LOG("Grand Coop IV Loader hooked cleanly. Waiting for in-game tick.");
    }

    void Shutdown(bool processTerminating) {
        shuttingDown_.store(true);
        CloseDownloadSocket();
        UnloadPayload(!processTerminating);
        if (wsaReady_) {
            WSACleanup();
            wsaReady_ = false;
        }
        IVHooks::Instance().RemoveCrashLogger();
        IVHooks::Instance().RemoveGameProcessHook();
        Logger::Instance().Shutdown();
    }

    static void OnGameTickStatic() {
        Instance().OnGameTick();
    }

private:
    struct ToastItem {
        std::string text;
        uint32_t    createdMs  = 0;
        uint32_t    durationMs = 4500;
    };

    struct MenuRow {
        std::string label;
        std::string value;
        bool        accent   = false;
        bool        disabled = false;
    };

    // --- LoaderHostApi Callbacks ---
    static void HostLogCallback(const char* msg) {
        Logger::Instance().LogLine(msg);
    }

    static void HostRequestHotReloadCallback(uint64_t expectedHash, const char* reason) {
        Instance().QueueHotReloadFromPayload(expectedHash, reason);
    }

    static void HostOpenConnectMenuCallback() {
        Instance().OpenConnectMenuFromPayload();
    }

    static void HostSetLastNativeHashCallback(uint32_t hash) {
        IVHooks::Instance().SetLastNativeHash(hash);
    }

    static void HostSetTickPhaseCallback(const char* phase) {
        IVHooks::Instance().SetTickPhase(phase);
    }

    void QueueHotReloadFromPayload(uint64_t expectedHash, const char* reason) {
        pendingReloadRequested_ = true;
        pendingReloadHash_      = expectedHash;
        pendingReloadReason_    = (reason && reason[0]) ? reason : "Server pushed client update";
    }

    void OpenConnectMenuFromPayload() {
        pendingOpenMenu_ = true;
    }

    // --- Main Per-Frame Tick (runs inside GTA IV's CGameProcess main thread) ---
    void OnGameTick() {
        if (shuttingDown_.load()) return;
        if (inTick_.exchange(true)) return;
        CeRemotePad::BeginFrame();

        uint32_t nowMs = GetTickCount();

        if (IVHooks::Instance().IsLoadscreenShown() || !iv::DoesCharExist(iv::GetLocalPlayerPed())) {
            if (pOnTick_) pOnTick_(); // Payload defers gameplay events until a safe frame.
            inTick_.store(false);
            return;
        }

        const bool pauseMenuOpen = iv::IsPauseMenuActive();

        // First live frame in Liberty City
        if (!firstWorldTickDone_ && !pauseMenuOpen) {
            firstWorldTickDone_ = true;
            PushToast("Grand Coop IV ready - Press F9 to Connect / Update");
            if (cfg_.autoConnect) {
                BeginConnectOrUpdate(false, false, 0);
            }
        }

        // 1. Tick active payload (keep running during pause menu so co-op never freezes!)
        if (pOnTick_) {
            pOnTick_();
        }

        // 2. Process deferred requests raised during pOnTick_()
        if (pendingOpenMenu_ && !pauseMenuOpen) {
            pendingOpenMenu_ = false;
            OpenMenu();
        }
        if (pendingReloadRequested_) {
            pendingReloadRequested_ = false;
            uint64_t targetHash = pendingReloadHash_;
            GCIV_LOG("Loader: Executing deferred hot-reload (reason='%s' expectedHash=%08X%08X)",
                     pendingReloadReason_.c_str(),
                     static_cast<uint32_t>(targetHash >> 32),
                     static_cast<uint32_t>(targetHash & 0xFFFFFFFFu));
            BeginConnectOrUpdate(true, true, targetHash);
        }

        // 3. Tick non-blocking UDP updater & hot-swap state machine
        IVHooks::Instance().SetTickPhase("loader.Update");
        TickUpdater(nowMs);

        // 4. Handle F9 hotkey & render built-in Connect/Auto-Updater UI (skip while GTA pause menu is open)
        if (!pauseMenuOpen) {
            IVHooks::Instance().SetTickPhase("loader.UI");
            TickUI(nowMs);
        }

        IVHooks::Instance().SetTickPhase("idle");
        inTick_.store(false);
    }

    // --- Config Persistence (preserves payload-side F7 toggles on disk) ---
    void SaveNetworkSettingsToIni() {
        ClientConfig diskCfg;
        diskCfg.Load();
        diskCfg.serverIp    = cfg_.serverIp;
        diskCfg.serverPort  = cfg_.serverPort;
        diskCfg.username    = cfg_.username;
        diskCfg.autoConnect = cfg_.autoConnect;
        diskCfg.Save();
        cfg_ = diskCfg;
    }

    // --- Winsock & Cache Helpers ---
    bool EnsureWinsock() {
        if (wsaReady_) return true;
        WSADATA wsa{};
        int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
        if (rc != 0) {
            GCIV_LOG("Loader ERROR: WSAStartup failed (%d)", rc);
            return false;
        }
        wsaReady_ = true;
        return true;
    }

    void CloseDownloadSocket() {
        if (dlSock_ != INVALID_SOCKET) {
            closesocket(dlSock_);
            dlSock_ = INVALID_SOCKET;
        }
    }

    void AbortDownload() {
        CloseDownloadSocket();
        updateState_       = UpdateState::Idle;
        dlBuffer_.clear();
        dlBuffer_.shrink_to_fit();
        dlChunkReceived_.clear();
        dlChunkLastReqMs_.clear();
        dlReceivedChunks_  = 0;
        dlTotalChunks_     = 0;
        dlTotalBytes_      = 0;
        dlWindowBase_      = 0;
    }

    std::string GetCacheDir() const {
        return Logger::Instance().GetAsiDir() + "GrandCoopIV_cache\\";
    }

    std::string GetCacheDllPath(uint64_t hash) const {
        return GetCacheDir() + "client_" + FormatHashHex16(hash) + ".dll";
    }

    bool VerifyCachedFile(const std::string& path, uint32_t expectedBytes, uint64_t expectedHash) const {
        std::vector<uint8_t> bytes;
        if (!ReadFileBytes(path, bytes)) return false;
        if (expectedBytes > 0 && bytes.size() != static_cast<size_t>(expectedBytes)) return false;
        return ComputeFnv1a64(bytes.data(), bytes.size()) == expectedHash;
    }

    std::string FindLocalFallbackDll(uint64_t& outHash) const {
        // 1. Direct plugins/GrandCoopIV.Client.dll
        std::string directPath = Logger::Instance().GetAsiDir() + "GrandCoopIV.Client.dll";
        std::vector<uint8_t> bytes;
        if (ReadFileBytes(directPath, bytes)) {
            outHash = ComputeFnv1a64(bytes.data(), bytes.size());
            return directPath;
        }

        // 2. Most recently modified cached DLL in plugins/GrandCoopIV_cache/client_*.dll
        std::string cacheDir = GetCacheDir();
        std::string pattern  = cacheDir + "client_*.dll";
        WIN32_FIND_DATAA fd{};
        HANDLE hFind = FindFirstFileA(pattern.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return {};

        std::string bestPath;
        ULONGLONG bestTime = 0;
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
            ULONGLONG ft = (static_cast<ULONGLONG>(fd.ftLastWriteTime.dwHighDateTime) << 32) |
                           static_cast<ULONGLONG>(fd.ftLastWriteTime.dwLowDateTime);
            if (ft >= bestTime) {
                bestTime = ft;
                bestPath = cacheDir + fd.cFileName;
            }
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);

        if (!bestPath.empty() && ReadFileBytes(bestPath, bytes)) {
            outHash = ComputeFnv1a64(bytes.data(), bytes.size());
            return bestPath;
        }
        return {};
    }

    void PruneOldCacheDlls(const std::string& keepPath1, const std::string& keepPath2) {
        std::string cacheDir = GetCacheDir();
        std::string pattern  = cacheDir + "client_*.dll";
        WIN32_FIND_DATAA fd{};
        HANDLE hFind = FindFirstFileA(pattern.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;

        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
            std::string full = cacheDir + fd.cFileName;
            if (_stricmp(full.c_str(), keepPath1.c_str()) == 0) continue;
            if (!keepPath2.empty() && _stricmp(full.c_str(), keepPath2.c_str()) == 0) continue;
            // Ignore failures (e.g. if a previous DLL is still mapped)
            DeleteFileA(full.c_str());
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);
    }

    // --- UDP Packet Helpers for Downloader ---
    int SendDlPacket(MsgType type, const void* payload, size_t payloadLen) {
        if (dlSock_ == INVALID_SOCKET) return WSAENOTSOCK;
        if (payloadLen > MAX_PACKET_BYTES - sizeof(PacketHeader)) return WSAEMSGSIZE;

        uint8_t buf[MAX_PACKET_BYTES];
        PacketHeader hdr{};
        hdr.magic    = PROTO_MAGIC;
        hdr.version  = PROTO_VERSION;
        hdr.type     = static_cast<uint8_t>(type);
        hdr.flags    = FLAG_NONE;
        hdr.seq      = dlNextSeq_++;
        hdr.senderId = 0;

        std::memcpy(buf, &hdr, sizeof(hdr));
        if (payload && payloadLen > 0) {
            std::memcpy(buf + sizeof(hdr), payload, payloadLen);
        }
        const int bytes = static_cast<int>(sizeof(hdr) + payloadLen);
        const int sent = sendto(dlSock_, reinterpret_cast<const char*>(buf), bytes, 0,
                                reinterpret_cast<const sockaddr*>(&dlServerAddr_), sizeof(dlServerAddr_));
        if (sent == SOCKET_ERROR) return WSAGetLastError();
        return sent == bytes ? 0 : WSAEMSGSIZE;
    }

    void BeginConnectOrUpdate(bool isServerPush, bool forceCheck, uint64_t expectedHash) {
        if (!isServerPush) {
            SaveNetworkSettingsToIni();
        }
        AbortDownload();

        if (!EnsureWinsock()) {
            statusText_ = "Winsock init failed";
            PushToast("Network error: Winsock initialization failed");
            return;
        }

        addrinfo hints{};
        hints.ai_family   = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        hints.ai_protocol = IPPROTO_UDP;

        char portStr[16] = {};
        std::snprintf(portStr, sizeof(portStr), "%u", static_cast<unsigned>(cfg_.serverPort));

        addrinfo* res = nullptr;
        int rc = getaddrinfo(cfg_.serverIp.c_str(), portStr, &hints, &res);
        if (rc != 0 || !res) {
            statusText_ = "Server unreachable - check IP/port";
            PushToast("Server unreachable - check IP/port");
            GCIV_LOG("Loader: getaddrinfo failed for %s:%u (err=%d)", cfg_.serverIp.c_str(), cfg_.serverPort, rc);
            return;
        }

        std::memset(&dlServerAddr_, 0, sizeof(dlServerAddr_));
        std::memcpy(&dlServerAddr_, res->ai_addr,
                    std::min(sizeof(dlServerAddr_), static_cast<size_t>(res->ai_addrlen)));
        freeaddrinfo(res);

        dlSock_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (dlSock_ == INVALID_SOCKET) {
            statusText_ = "UDP socket creation failed";
            PushToast("Network error: UDP socket creation failed");
            return;
        }

        u_long nonBlocking = 1;
        ioctlsocket(dlSock_, FIONBIO, &nonBlocking);

        int bufSize = 262144;
        setsockopt(dlSock_, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));
        setsockopt(dlSock_, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));

        dlNextSeq_        = 1;
        manifest_         = {};
        isServerPush_     = isServerPush;
        forceCheck_       = forceCheck;
        expectedPushHash_ = expectedHash;
        updateState_      = UpdateState::CheckingManifest;
        statusText_       = "Checking server for update...";

        GCIV_LOG("Loader: Querying client manifest from %s:%u (loadedHash=%08X%08X force=%d)",
                 cfg_.serverIp.c_str(), cfg_.serverPort,
                 static_cast<uint32_t>(loadedPayloadHash_ >> 32),
                 static_cast<uint32_t>(loadedPayloadHash_ & 0xFFFFFFFFu),
                 forceCheck ? 1 : 0);
    }

    void TickUpdater(uint32_t nowMs) {
        if (updateState_ == UpdateState::Idle) return;

        if (updateState_ == UpdateState::ReadyToHotSwap) {
            PerformHotSwap();
            return;
        }

        // Drain up to 64 incoming UDP packets per tick
        uint8_t pkt[2048];
        for (int iter = 0; iter < 64 && dlSock_ != INVALID_SOCKET; ++iter) {
            sockaddr_in from{};
            int fromLen = sizeof(from);
            int n = recvfrom(dlSock_, reinterpret_cast<char*>(pkt), sizeof(pkt), 0,
                             reinterpret_cast<sockaddr*>(&from), &fromLen);
            if (n == SOCKET_ERROR) {
                int err = WSAGetLastError();
                if (err == WSAEWOULDBLOCK || err == WSAECONNRESET) break;
                break;
            }
            if (n < static_cast<int>(sizeof(PacketHeader))) continue;

            PacketHeader hdr{};
            std::memcpy(&hdr, pkt, sizeof(hdr));
            if (hdr.magic != PROTO_MAGIC || hdr.version != PROTO_VERSION) continue;

            if ((hdr.flags & FLAG_RELIABLE) != 0) {
                AckPayload ack{ hdr.seq };
                SendDlPacket(MsgType::Ack, &ack, sizeof(ack));
            }

            const uint8_t* payload = pkt + sizeof(PacketHeader);
            size_t payloadLen = static_cast<size_t>(n) - sizeof(PacketHeader);
            MsgType type = static_cast<MsgType>(hdr.type);

            if (updateState_ == UpdateState::CheckingManifest &&
                type == MsgType::ClientManifestResp &&
                payloadLen >= sizeof(ClientManifestRespPayload)) {
                ClientManifestRespPayload resp{};
                std::memcpy(&resp, payload, sizeof(resp));
                HandleManifestResp(resp, nowMs);
                if (updateState_ == UpdateState::Idle || updateState_ == UpdateState::ReadyToHotSwap) {
                    break;
                }
            } else if (updateState_ == UpdateState::Downloading &&
                       type == MsgType::ClientChunkData &&
                       payloadLen >= offsetof(ClientChunkDataPayload, data)) {
                HandleChunkData(payload, payloadLen, nowMs);
                if (updateState_ != UpdateState::Downloading) {
                    break;
                }
            }
        }

        if (updateState_ == UpdateState::CheckingManifest) {
            if (manifest_.Due(nowMs)) {
                if (manifest_.Exhausted()) {
                    GCIV_LOG("Loader: Manifest %s for %s:%u (sent=%u attempts=%u lastSendError=%d)",
                             manifest_.sent ? "reply timed out" : "send failed",
                             cfg_.serverIp.c_str(), cfg_.serverPort, manifest_.sent,
                             manifest_.attempts, manifest_.lastError);
                    AbortDownload();
                    statusText_ = "Server unreachable - check IP/port";
                    PushToast("Server unreachable - check IP/port");
                    return;
                }
                ClientManifestReqPayload req{};
                req.cachedHash       = forceCheck_ ? 0ULL : loadedPayloadHash_;
                req.loaderAbiVersion = LOADER_ABI_VERSION;
                req.reserved         = 0;
                const int err = SendDlPacket(MsgType::ClientManifestReq, &req, sizeof(req));
                if (err && err != manifest_.lastError)
                    GCIV_LOG("Loader: Manifest sendto failed (Winsock error %d)", err);
                manifest_.Record(nowMs, err);
            }
        } else if (updateState_ == UpdateState::Downloading) {
            // Update live progress line
            uint32_t pct = (dlTotalChunks_ > 0)
                ? static_cast<uint32_t>((static_cast<uint64_t>(dlReceivedChunks_) * 100ULL) / dlTotalChunks_)
                : 0u;
            uint32_t totalKb = (dlTotalBytes_ + 1023u) / 1024u;
            uint32_t doneKb  = static_cast<uint32_t>((static_cast<uint64_t>(dlReceivedChunks_) * dlChunkSize_) / 1024ULL);
            if (doneKb > totalKb) doneKb = totalKb;

            char prog[96] = {};
            std::snprintf(prog, sizeof(prog), "Downloading update %u%% (%u/%u KB)...",
                          static_cast<unsigned>(pct),
                          static_cast<unsigned>(doneKb),
                          static_cast<unsigned>(totalKb));
            statusText_ = prog;

            // Check completion
            if (dlReceivedChunks_ >= dlTotalChunks_ && dlTotalChunks_ > 0) {
                FinishDownloadAndPrepareSwap();
                return;
            }

            // Watchdog timeout (8s without progress)
            if (nowMs >= dlLastProgressMs_ && (nowMs - dlLastProgressMs_ >= 8000)) {
                GCIV_LOG("Loader: Download stalled at %u/%u chunks",
                         static_cast<unsigned>(dlReceivedChunks_),
                         static_cast<unsigned>(dlTotalChunks_));
                AbortDownload();
                statusText_ = "Download timed out - retry";
                PushToast("Update download timed out - please retry");
                return;
            }

            // Sliding-window chunk requester (window of 16 missing chunks, 120ms re-request interval)
            SendSlidingWindowRequests(nowMs);
        } else if (updateState_ == UpdateState::ReadyToHotSwap) {
            PerformHotSwap();
        }
    }

    void HandleManifestResp(const ClientManifestRespPayload& resp, uint32_t nowMs) {
        GCIV_LOG("Loader: ManifestResp hasPayload=%u hash=%08X%08X bytes=%u chunks=%u chunkSize=%u",
                 static_cast<unsigned>(resp.hasPayload),
                 static_cast<uint32_t>(resp.payloadHash >> 32),
                 static_cast<uint32_t>(resp.payloadHash & 0xFFFFFFFFu),
                 static_cast<unsigned>(resp.totalBytes),
                 static_cast<unsigned>(resp.totalChunks),
                 static_cast<unsigned>(resp.chunkSize));

        if (resp.reserved != update::PayloadId) return;
        if (resp.hasPayload == 0) {
            AbortDownload();
            uint64_t fallbackHash = 0;
            std::string fallbackPath = FindLocalFallbackDll(fallbackHash);
            if (!fallbackPath.empty()) {
                GCIV_LOG("Loader: Server hosts no payload; using local fallback %s", fallbackPath.c_str());
                pendingDllPath_ = fallbackPath;
                pendingDllHash_ = fallbackHash;
                statusText_     = "Hot-reloading client...";
                updateState_    = UpdateState::ReadyToHotSwap;
            } else {
                statusText_ = "Server has no GrandCoopIV.Client.dll hosted";
                PushToast("Server has no GrandCoopIV.Client.dll hosted");
            }
            return;
        }

        // Sanity-check manifest fields
        uint32_t expectedChunks = (resp.chunkSize > 0)
            ? ((resp.totalBytes + resp.chunkSize - 1u) / resp.chunkSize)
            : 0u;
        if (resp.totalBytes == 0 ||
            resp.totalBytes > 32u * 1024u * 1024u ||
            resp.chunkSize == 0 ||
            resp.chunkSize > PAYLOAD_CHUNK_BYTES ||
            resp.totalChunks == 0 ||
            resp.totalChunks != expectedChunks) {
            GCIV_LOG("Loader ERROR: Malformed manifest from server");
            AbortDownload();
            statusText_ = "Invalid manifest from server";
            PushToast("Invalid client update manifest from server");
            return;
        }

        // Check local disk cache first (0 ms Cache HIT!)
        std::string cachePath = GetCacheDllPath(resp.payloadHash);
        if (VerifyCachedFile(cachePath, resp.totalBytes, resp.payloadHash)) {
            CloseDownloadSocket();
            bool alreadyLoadedSame = (hPayload_ != nullptr && loadedPayloadHash_ == resp.payloadHash);
            bool alreadyConnected  = (pIsConnected_ != nullptr && pIsConnected_());
            if (alreadyLoadedSame && alreadyConnected && !isServerPush_) {
                updateState_ = UpdateState::Idle;
                statusText_  = "Connected (Live)";
                PushToast("Grand Coop IV is up to date!");
                return;
            }
            GCIV_LOG("Loader: Cache HIT (%s) - skipping download", cachePath.c_str());
            pendingDllPath_ = cachePath;
            pendingDllHash_ = resp.payloadHash;
            statusText_     = "Hot-reloading client...";
            updateState_    = UpdateState::ReadyToHotSwap;
            return;
        }

        // Cache MISS -> start UDP sliding-window stream
        dlHash_           = resp.payloadHash;
        dlTotalBytes_     = resp.totalBytes;
        dlTotalChunks_    = resp.totalChunks;
        dlChunkSize_      = resp.chunkSize;
        dlReceivedChunks_ = 0;
        dlWindowBase_     = 0;
        dlStartMs_        = nowMs;
        dlLastProgressMs_ = nowMs;

        dlBuffer_.assign(dlTotalBytes_, 0);
        dlChunkReceived_.assign(dlTotalChunks_, 0);
        dlChunkLastReqMs_.assign(dlTotalChunks_, 0);

        updateState_ = UpdateState::Downloading;
        statusText_  = "Downloading update 0%...";
        GCIV_LOG("Loader: Cache MISS - streaming %u bytes (%u chunks) from server...",
                 static_cast<unsigned>(dlTotalBytes_),
                 static_cast<unsigned>(dlTotalChunks_));

        SendSlidingWindowRequests(nowMs);
    }

    void HandleChunkData(const uint8_t* payload, size_t payloadLen, uint32_t nowMs) {
        uint64_t pktHash = 0;
        uint32_t chunkIdx = 0;
        uint16_t dataLen = 0;
        std::memcpy(&pktHash,  payload + offsetof(ClientChunkDataPayload, payloadHash), sizeof(pktHash));
        std::memcpy(&chunkIdx, payload + offsetof(ClientChunkDataPayload, chunkIndex),  sizeof(chunkIdx));
        std::memcpy(&dataLen,  payload + offsetof(ClientChunkDataPayload, dataLen),     sizeof(dataLen));

        if (pktHash != dlHash_ || chunkIdx >= dlTotalChunks_) return;
        if (dataLen == 0 || dataLen > dlChunkSize_) return;
        if (payloadLen < offsetof(ClientChunkDataPayload, data) + dataLen) return;

        size_t byteOffset = static_cast<size_t>(chunkIdx) * static_cast<size_t>(dlChunkSize_);
        if (byteOffset + dataLen > dlBuffer_.size()) return;

        if (!dlChunkReceived_[chunkIdx]) {
            std::memcpy(dlBuffer_.data() + byteOffset,
                        payload + offsetof(ClientChunkDataPayload, data),
                        dataLen);
            dlChunkReceived_[chunkIdx] = 1;
            ++dlReceivedChunks_;
            dlLastProgressMs_ = nowMs;
        }
    }

    void SendSlidingWindowRequests(uint32_t nowMs) {
        while (dlWindowBase_ < dlTotalChunks_ && dlChunkReceived_[dlWindowBase_] != 0) {
            ++dlWindowBase_;
        }
        if (dlWindowBase_ >= dlTotalChunks_) return;

        static constexpr uint32_t kWindowSize   = 16;
        static constexpr uint32_t kRetransmitMs = 120;

        uint32_t missingCount = 0;
        uint32_t i = dlWindowBase_;
        while (i < dlTotalChunks_ && missingCount < kWindowSize) {
            if (dlChunkReceived_[i] != 0) {
                ++i;
                continue;
            }

            bool due = (dlChunkLastReqMs_[i] == 0) ||
                       (nowMs >= dlChunkLastReqMs_[i] && (nowMs - dlChunkLastReqMs_[i] >= kRetransmitMs));
            if (!due) {
                ++missingCount;
                ++i;
                continue;
            }

            // Group contiguous due-missing chunks into a single burst (1..16)
            uint32_t burstStart = i;
            uint16_t burstCount = 0;
            while (i < dlTotalChunks_ && missingCount < kWindowSize && burstCount < kWindowSize) {
                if (dlChunkReceived_[i] != 0) break;
                bool itemDue = (dlChunkLastReqMs_[i] == 0) ||
                               (nowMs >= dlChunkLastReqMs_[i] && (nowMs - dlChunkLastReqMs_[i] >= kRetransmitMs));
                if (!itemDue) break;
                dlChunkLastReqMs_[i] = nowMs;
                ++burstCount;
                ++missingCount;
                ++i;
            }

            if (burstCount > 0) {
                ClientChunkReqPayload req{};
                req.payloadHash = dlHash_;
                req.startChunk  = burstStart;
                req.count       = burstCount;
                req.reserved    = 0;
                SendDlPacket(MsgType::ClientChunkReq, &req, sizeof(req));
            }
        }
    }

    void FinishDownloadAndPrepareSwap() {
        CloseDownloadSocket();
        uint32_t elapsedMs = (GetTickCount() >= dlStartMs_) ? (GetTickCount() - dlStartMs_) : 0;
        uint64_t computed  = ComputeFnv1a64(dlBuffer_.data(), dlBuffer_.size());
        if (computed != dlHash_) {
            GCIV_LOG("Loader ERROR: Downloaded payload hash mismatch (got=%08X%08X expected=%08X%08X)",
                     static_cast<uint32_t>(computed >> 32),
                     static_cast<uint32_t>(computed & 0xFFFFFFFFu),
                     static_cast<uint32_t>(dlHash_ >> 32),
                     static_cast<uint32_t>(dlHash_ & 0xFFFFFFFFu));
            AbortDownload();
            statusText_ = "Download checksum failed - retry";
            PushToast("Update checksum mismatch - please retry");
            return;
        }

        std::string cacheDir = GetCacheDir();
        CreateDirectoryA(cacheDir.c_str(), nullptr);
        std::string cachePath = GetCacheDllPath(dlHash_);

        if (!WriteFileBytes(cachePath, dlBuffer_.data(), dlBuffer_.size())) {
            GCIV_LOG("Loader ERROR: Failed to write cached payload to %s (err=%lu)",
                     cachePath.c_str(), GetLastError());
            AbortDownload();
            statusText_ = "Failed to save update to cache";
            PushToast("Failed to write client update cache");
            return;
        }

        GCIV_LOG("Loader: Downloaded & verified %u bytes in %ums -> %s",
                 static_cast<unsigned>(dlBuffer_.size()),
                 static_cast<unsigned>(elapsedMs),
                 cachePath.c_str());

        uint64_t finalHash = dlHash_;
        dlBuffer_.clear();
        dlBuffer_.shrink_to_fit();
        dlChunkReceived_.clear();
        dlChunkLastReqMs_.clear();

        PruneOldCacheDlls(cachePath, loadedDllPath_);

        pendingDllPath_ = cachePath;
        pendingDllHash_ = finalHash;
        statusText_     = "Hot-reloading client...";
        updateState_    = UpdateState::ReadyToHotSwap;
    }

    void UnloadPayload(bool callFreeLibrary) {
        if (!hPayload_) return;
        GCIV_LOG("Loader: Unloading payload (%s)...", loadedDllPath_.c_str());
        if (pShutdown_) {
            pShutdown_();
        }
        pInit_        = nullptr;
        pOnTick_      = nullptr;
        pShutdown_    = nullptr;
        pIsConnected_ = nullptr;
        pIsMenuOpen_  = nullptr;
        pCanHotSwap_  = nullptr;

        if (callFreeLibrary) {
            FreeLibrary(hPayload_);
        }
        hPayload_          = nullptr;
        loadedPayloadHash_ = 0;
        loadedDllPath_.clear();
        IVHooks::Instance().SetPayloadBase(0);
    }

    void PerformHotSwap() {
        if (pCanHotSwap_ && !pCanHotSwap_()) return;
        updateState_ = UpdateState::Idle;
        bool wasUpdate = (hPayload_ != nullptr);
        std::string newPath = pendingDllPath_;
        uint64_t newHash    = pendingDllHash_;

        reload::SwapScope handoff(wasUpdate && isServerPush_);
        // 1. Cleanly unload previous payload DLL
        if (hPayload_) {
            UnloadPayload(true);
        }

        // 2. Load new payload DLL
        HMODULE hNew = LoadLibraryA(newPath.c_str());
        if (!hNew) {
            GCIV_LOG("Loader ERROR: LoadLibraryA('%s') failed (err=%lu)", newPath.c_str(), GetLastError());
            statusText_ = "Failed to load client DLL";
            PushToast("Failed to load GrandCoopIV.Client.dll");
            return;
        }

        auto fnInit     = reinterpret_cast<PayloadInitFn>(reinterpret_cast<void*>(GetProcAddress(hNew, "GCIV_Init")));
        auto fnTick     = reinterpret_cast<PayloadTickFn>(reinterpret_cast<void*>(GetProcAddress(hNew, "GCIV_OnTick")));
        auto fnShutdown = reinterpret_cast<PayloadShutdownFn>(reinterpret_cast<void*>(GetProcAddress(hNew, "GCIV_Shutdown")));
        auto fnIsConn   = reinterpret_cast<PayloadIsConnectedFn>(reinterpret_cast<void*>(GetProcAddress(hNew, "GCIV_IsConnected")));
        auto fnIsMenu   = reinterpret_cast<PayloadIsMenuOpenFn>(reinterpret_cast<void*>(GetProcAddress(hNew, "GCIV_IsMenuOpen")));
        auto fnCanSwap  = reinterpret_cast<PayloadCanHotSwapFn>(reinterpret_cast<void*>(GetProcAddress(hNew, "GCIV_CanHotSwap")));

        if (!fnInit || !fnTick || !fnShutdown || !fnIsConn || !fnIsMenu) {
            GCIV_LOG("Loader ERROR: Payload DLL missing required GCIV_* exports");
            FreeLibrary(hNew);
            statusText_ = "Invalid client DLL exports";
            PushToast("Client DLL is missing required exports");
            return;
        }

        // 3. Populate LoaderHostApi
        LoaderHostApi api{};
        IVHooks::Instance().PopulateLoaderHostApi(api);

        std::string pluginsDir = Logger::Instance().GetAsiDir();
        std::string iniPath    = cfg_.GetIniPath();
        std::strncpy(api.pluginsDir, pluginsDir.c_str(), sizeof(api.pluginsDir) - 1);
        std::strncpy(api.iniPath,    iniPath.c_str(),    sizeof(api.iniPath) - 1);
        std::strncpy(api.serverIp,   cfg_.serverIp.c_str(), sizeof(api.serverIp) - 1);
        api.serverPort        = cfg_.serverPort;
        api.autoConnectNow    = 1;
        api.reserved          = 0;
        std::strncpy(api.username, cfg_.username.c_str(), sizeof(api.username) - 1);
        api.loadedPayloadHash = newHash;

        api.logFn                   = &LoaderApp::HostLogCallback;
        api.requestHotReloadFn      = &LoaderApp::HostRequestHotReloadCallback;
        api.openLoaderConnectMenuFn = &LoaderApp::HostOpenConnectMenuCallback;
        api.setLastNativeHashFn     = &LoaderApp::HostSetLastNativeHashCallback;
        api.setTickPhaseFn          = &LoaderApp::HostSetTickPhaseCallback;

        IVHooks::Instance().SetPayloadBase(reinterpret_cast<uintptr_t>(hNew));
        if (!fnInit(&api)) {
            GCIV_LOG("Loader ERROR: GCIV_Init returned false");
            FreeLibrary(hNew);
            IVHooks::Instance().SetPayloadBase(0);
            statusText_ = "Client init failed";
            PushToast("Grand Coop IV client init failed");
            return;
        }

        hPayload_          = hNew;
        pInit_             = fnInit;
        pOnTick_           = fnTick;
        pShutdown_         = fnShutdown;
        pIsConnected_      = fnIsConn;
        pIsMenuOpen_       = fnIsMenu;
        pCanHotSwap_       = fnCanSwap;
        loadedPayloadHash_ = newHash;
        loadedDllPath_     = newPath;

        // Clean up the previously loaded cache file now that FreeLibrary released its lock
        PruneOldCacheDlls(loadedDllPath_, "");

        statusText_ = "Connecting...";
        GCIV_LOG("Loader: Payload hot-loaded cleanly (base=0x%08X hash=%08X%08X)",
                 static_cast<uint32_t>(reinterpret_cast<uintptr_t>(hNew)),
                 static_cast<uint32_t>(newHash >> 32),
                 static_cast<uint32_t>(newHash & 0xFFFFFFFFu));
    }

    // --- Built-In F9 Quick Connect & Auto-Updater UI ---
    void PushToast(const std::string& text) {
        uint32_t now = GetTickCount();
        if (!toasts_.empty() && toasts_.back().text == text &&
            now >= toasts_.back().createdMs && (now - toasts_.back().createdMs < 1500)) {
            return;
        }
        toasts_.push_back({ text, now, 4500 });
        while (toasts_.size() > 4) toasts_.pop_front();
        GCIV_LOG("[Loader Toast] %s", text.c_str());
    }

    bool IsGameWindowFocused() const {
        HWND fg = GetForegroundWindow();
        if (!fg) return false;
        DWORD fgPid = 0;
        GetWindowThreadProcessId(fg, &fgPid);
        return fgPid == GetCurrentProcessId();
    }

    bool WasKeyJustPressed(int vk) {
        if (vk < 0 || vk >= 256) return false;
        bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
        bool just = down && !prevKeyDown_[vk];
        prevKeyDown_[vk] = down;
        return just;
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

    void SnapshotKeys() {
        for (int k = 0; k < 256; ++k) {
            prevKeyDown_[k] = (GetAsyncKeyState(k) & 0x8000) != 0;
        }
    }

    void OpenMenu() {
        // Reload non-network toggles from disk so we never clobber F7 changes
        ClientConfig diskCfg;
        diskCfg.Load();
        cfg_          = diskCfg;
        menuOpen_     = true;
        selectedIdx_  = 0;
        editingField_ = -1;
        SnapshotKeys();
    }

    void CloseMenu() {
        if (menuOpen_) {
            menuOpen_     = false;
            editingField_ = -1;
            ReleaseControlsIfNeeded();
        }
    }

    void LockControls() {
        iv::SetPlayerControl(iv::GetPlayerId(), false);
        iv::SetCameraControlsDisabledWithPlayerControls(true);
        controlsLocked_ = true;
    }

    void ReleaseControlsIfNeeded() {
        if (controlsLocked_) {
            bool payloadMenuOpen = (pIsMenuOpen_ != nullptr && pIsMenuOpen_());
            if (!payloadMenuOpen) {
                iv::SetPlayerControl(iv::GetPlayerId(), true);
                iv::SetCameraControlsDisabledWithPlayerControls(false);
            }
            controlsLocked_ = false;
        }
    }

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

    void TickUI(uint32_t nowMs) {
        bool focused = IsGameWindowFocused();

        if (focused && editingField_ < 0) {
            if (WasKeyJustPressed(VK_F9)) {
                if (menuOpen_) CloseMenu();
                else OpenMenu();
            } else if (menuOpen_ && (WasKeyJustPressed(VK_F7) || WasKeyJustPressed(VK_F6))) {
                // Hand off cleanly if user opens F7/F6 while F9 is open
                CloseMenu();
            }
        }

        if (menuOpen_) {
            LockControls();
            RenderConnectMenu(focused);
        } else {
            ReleaseControlsIfNeeded();
        }

        DrawToasts(nowMs);
    }

    std::string ComputeLiveStatusLine() const {
        if (updateState_ != UpdateState::Idle) {
            return statusText_;
        }
        if (pIsConnected_ && pIsConnected_()) {
            return "Connected (Live)";
        }
        if (hPayload_) {
            return statusText_.empty() ? "Client Loaded (Offline)" : statusText_;
        }
        return statusText_.empty() ? "Ready" : statusText_;
    }

    void RenderConnectMenu(bool focused) {
        const EpisodeTheme& theme =
            GetEpisodeTheme(IVHooks::Instance().GetCurrentEpisodeMemory());

        if (editingField_ >= 0 && focused) {
            PollTextEditKeys();
        }

        std::string ipDisp   = (editingField_ == 0) ? (editBuf_ + "_") : cfg_.serverIp;
        std::string portDisp = (editingField_ == 1) ? (editBuf_ + "_") : std::to_string(cfg_.serverPort);
        std::string userDisp = (editingField_ == 2) ? (editBuf_ + "_") : cfg_.username;

        bool busy       = (updateState_ != UpdateState::Idle);
        bool isLive     = (pIsConnected_ != nullptr && pIsConnected_());
        bool canDisconn = (busy || hPayload_ != nullptr);

        std::vector<MenuRow> rows = {
            { "Server IP / Host",   ipDisp,                               false, busy },
            { "Server Port",        portDisp,                             false, busy },
            { "Username",           userDisp,                             false, busy },
            { "Auto-Connect",       cfg_.autoConnect ? "ON" : "OFF",      false, false },
            { "Connect / Update",   isLive ? "[ONLINE]" : (busy ? "[...]" : "[ENTER]"), true, busy },
            { "Disconnect",         canDisconn ? "[ENTER]" : "Offline",   false, !canDisconn },
            { "Force Check Update", busy ? "[...]" : "[ENTER]",           false, busy },
            { "Close Menu",         "[F9 / ESC]",                         false, false },
        };

        const float panelX  = 0.04f;
        const float panelY  = 0.14f;
        const float panelW  = 0.35f;
        const float headerH = 0.056f;
        const float rowH    = 0.032f;
        const float footerH = 0.026f;
        const float noticeH = 0.024f;
        const int   count   = static_cast<int>(rows.size());
        selectedIdx_ = std::clamp(selectedIdx_, 0, count - 1);

        int action = 0;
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
                CloseMenu();
                return;
            }
        }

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

        // Outer frame + header
        float totalH = headerH + count * rowH + footerH + noticeH;
        DrawRectTL(panelX, panelY, panelW, totalH, theme.panelBg.r, theme.panelBg.g, theme.panelBg.b, theme.panelBg.a);
        DrawRectTL(panelX, panelY, panelW, 0.004f, theme.accent.r, theme.accent.g, theme.accent.b, theme.accent.a);
        DrawRectTL(panelX, panelY + 0.004f, panelW, headerH - 0.004f, theme.headerBg.r, theme.headerBg.g, theme.headerBg.b, theme.headerBg.a);

        std::string statusLine = ComputeLiveStatusLine();
        uint8_t sr = theme.textMuted.r, sg = theme.textMuted.g, sb = theme.textMuted.b;
        if (isLive && !busy) {
            sr = theme.success.r; sg = theme.success.g; sb = theme.success.b;
        } else if (busy) {
            sr = theme.accent.r; sg = theme.accent.g; sb = theme.accent.b;
        }
        DrawTextLeft(panelX + 0.012f, panelY + 0.010f, 0.27f, 0.41f, theme.accent.r, theme.accent.g, theme.accent.b, theme.accent.a, "GRAND COOP IV - CONNECT");
        DrawTextLeft(panelX + 0.012f, panelY + 0.036f, 0.17f, 0.26f, sr, sg, sb, 240, statusLine.c_str());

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
                uint8_t vr = sel ? 255 : 160;
                uint8_t vg = sel ? 235 : 210;
                uint8_t vb = sel ? 140 : 250;
                if (rows[i].disabled) {
                    if (sel) { vr = 198; vg = 208; vb = 224; }
                    else     { vr = 128; vg = 136; vb = 148; }
                }
                DrawTextRight(panelX + panelW - 0.012f, ry + 0.006f, 0.20f, 0.31f, vr, vg, vb, 255, rows[i].value.c_str());
            }
            ry += rowH;
        }

        // Controls footer
        const char* hint = (editingField_ >= 0)
            ? "Type value | ENTER: Save | ESC: Cancel"
            : "UP/DOWN: Select | ENTER: Edit/Run | F9: Close";
        DrawRectTL(panelX, ry, panelW, footerH, theme.footerBg.r, theme.footerBg.g, theme.footerBg.b, theme.footerBg.a);
        DrawTextLeft(panelX + 0.012f, ry + 0.005f, 0.16f, 0.24f, theme.textMuted.r, theme.textMuted.g, theme.textMuted.b, theme.textMuted.a, hint);
        ry += footerH;

        // Security trust notice
        DrawRectTL(panelX, ry, panelW, noticeH, 12, 16, 24, 245);
        DrawTextLeft(panelX + 0.012f, ry + 0.004f, 0.15f, 0.22f, 215, 185, 110, 220,
                     "Trusted servers only - server streams client updates");

        // Handle actions
        if (action == 10) {
            switch (selectedIdx_) {
                case 0: if (!busy) BeginTextEdit(0, cfg_.serverIp); break;
                case 1: if (!busy) BeginTextEdit(1, std::to_string(cfg_.serverPort)); break;
                case 2: if (!busy) BeginTextEdit(2, cfg_.username); break;
                case 3:
                    cfg_.autoConnect = !cfg_.autoConnect;
                    SaveNetworkSettingsToIni();
                    break;
                case 4:
                    if (!busy) {
                        BeginConnectOrUpdate(false, false, 0);
                    }
                    break;
                case 5:
                    if (canDisconn && (!pCanHotSwap_ || pCanHotSwap_())) {
                        AbortDownload();
                        UnloadPayload(true);
                        statusText_ = "Ready";
                        PushToast("Disconnected from server.");
                    }
                    break;
                case 6:
                    if (!busy) {
                        BeginConnectOrUpdate(false, true, 0);
                    }
                    break;
                case 7:
                    CloseMenu();
                    break;
                default:
                    break;
            }
        } else if ((action == -1 || action == 1) && selectedIdx_ == 3) {
            cfg_.autoConnect = !cfg_.autoConnect;
            SaveNetworkSettingsToIni();
        }
    }

    void DrawToasts(uint32_t nowMs) {
        const EpisodeTheme& theme =
            GetEpisodeTheme(IVHooks::Instance().GetCurrentEpisodeMemory());
        while (!toasts_.empty()) {
            const auto& front = toasts_.front();
            if (nowMs >= front.createdMs && (nowMs - front.createdMs >= front.durationMs)) {
                toasts_.pop_front();
            } else {
                break;
            }
        }
        if (toasts_.empty()) return;

        // The payload draws its own stack of up to 4 toasts from 0.060 down: stay below it.
        float ty = pOnTick_ ? 0.060f + 4 * 0.032f : 0.060f;
        for (const auto& t : toasts_) {
            uint32_t age = (nowMs >= t.createdMs) ? (nowMs - t.createdMs) : 0;
            uint8_t alpha = 230;
            if (age > t.durationMs - 600) {
                float rem = static_cast<float>(t.durationMs - age) / 600.0f;
                alpha = static_cast<uint8_t>(ClampF(rem, 0.0f, 1.0f) * 230.0f);
            }
            float w = ClampF(0.026f + static_cast<float>(t.text.size()) * 0.0056f, 0.18f, 0.50f);
            float x = 0.98f - w;
            DrawRectTL(x, ty, w, 0.028f, theme.panelBg.r, theme.panelBg.g, theme.panelBg.b, alpha);
            DrawRectTL(x, ty, 0.004f, 0.028f, theme.accent.r, theme.accent.g, theme.accent.b, alpha);
            DrawTextLeft(x + 0.010f, ty + 0.005f, 0.18f, 0.27f, theme.textPrimary.r, theme.textPrimary.g, theme.textPrimary.b, alpha, t.text.c_str());
            ty += 0.032f;
        }
    }

    void BeginTextEdit(int fieldIdx, const std::string& initial) {
        editingField_ = fieldIdx;
        editBuf_      = initial;
        SnapshotKeys();
    }

    void PollTextEditKeys() {
        if (WasKeyJustPressed(VK_ESCAPE)) {
            editingField_ = -1;
            return;
        }
        if (WasKeyJustPressed(VK_RETURN)) {
            if (editingField_ == 0 && !editBuf_.empty()) {
                cfg_.serverIp = ClientConfig::Trim(editBuf_).substr(0, 63);
            } else if (editingField_ == 1) {
                int p = std::atoi(editBuf_.c_str());
                if (p >= 1 && p <= 65535) cfg_.serverPort = static_cast<uint16_t>(p);
            } else if (editingField_ == 2) {
                cfg_.username = ClientConfig::SanitizeUsername(editBuf_);
            }
            SaveNetworkSettingsToIni();
            editingField_ = -1;
            return;
        }
        if (WasKeyJustPressed(VK_BACK)) {
            if (!editBuf_.empty()) editBuf_.pop_back();
            return;
        }

        bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        size_t maxLen = (editingField_ == 1) ? 5 : ((editingField_ == 2) ? 24 : 48);

        for (int d = 0; d <= 9; ++d) {
            if (WasKeyJustPressed('0' + d) || WasKeyJustPressed(VK_NUMPAD0 + d)) {
                if (editBuf_.size() < maxLen) editBuf_.push_back(static_cast<char>('0' + d));
            }
        }
        if (editingField_ == 1) return;

        for (int c = 'A'; c <= 'Z'; ++c) {
            if (WasKeyJustPressed(c)) {
                if (editBuf_.size() < maxLen) {
                    editBuf_.push_back(static_cast<char>(shift ? c : (c + 32)));
                }
            }
        }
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

    std::atomic<bool> shuttingDown_{ false };
    std::atomic<bool> inTick_{ false };
    bool              firstWorldTickDone_ = false;
    bool              wsaReady_           = false;

    ClientConfig      cfg_;

    // Hot-loaded payload DLL state
    HMODULE              hPayload_          = nullptr;
    PayloadInitFn        pInit_             = nullptr;
    PayloadTickFn        pOnTick_           = nullptr;
    PayloadShutdownFn    pShutdown_         = nullptr;
    PayloadIsConnectedFn pIsConnected_      = nullptr;
    PayloadIsMenuOpenFn  pIsMenuOpen_       = nullptr;
    PayloadCanHotSwapFn  pCanHotSwap_       = nullptr;
    uint64_t             loadedPayloadHash_ = 0;
    std::string          loadedDllPath_;

    // Deferred callbacks from payload
    bool        pendingReloadRequested_ = false;
    uint64_t    pendingReloadHash_      = 0;
    std::string pendingReloadReason_;
    bool        pendingOpenMenu_        = false;

    // Non-blocking UDP sliding-window downloader state
    UpdateState           updateState_      = UpdateState::Idle;
    SOCKET                dlSock_           = INVALID_SOCKET;
    sockaddr_in           dlServerAddr_{};
    uint32_t              dlNextSeq_        = 1;
    ManifestAttempts      manifest_{};
    bool                  isServerPush_     = false;
    bool                  forceCheck_       = false;
    uint64_t              expectedPushHash_ = 0;

    uint64_t              dlHash_           = 0;
    uint32_t              dlTotalBytes_     = 0;
    uint32_t              dlTotalChunks_    = 0;
    uint16_t              dlChunkSize_      = PAYLOAD_CHUNK_BYTES;
    uint32_t              dlReceivedChunks_ = 0;
    uint32_t              dlWindowBase_     = 0;
    uint32_t              dlStartMs_        = 0;
    uint32_t              dlLastProgressMs_ = 0;
    std::vector<uint8_t>  dlBuffer_;
    std::vector<uint8_t>  dlChunkReceived_;
    std::vector<uint32_t> dlChunkLastReqMs_;

    std::string           pendingDllPath_;
    uint64_t              pendingDllHash_   = 0;
    std::string           statusText_       = "Ready";

    // Loader UI state
    bool                  menuOpen_         = false;
    int                   selectedIdx_      = 0;
    bool                  controlsLocked_   = false;
    bool                  prevKeyDown_[256]{};
    float                 lastMouseX_       = -1.0f;
    float                 lastMouseY_       = -1.0f;
    int                   editingField_     = -1;
    std::string           editBuf_;
    std::deque<ToastItem> toasts_;
};

static DWORD WINAPI InitThreadProc(LPVOID param) {
    LoaderApp::Instance().InitializeOnThread(static_cast<HMODULE>(param));
    return 0;
}

} // namespace gciv

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ulReason, LPVOID lpReserved) {
    if (ulReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        HANDLE hThread = CreateThread(nullptr, 0, &gciv::InitThreadProc, hModule, 0, nullptr);
        if (hThread) {
            CloseHandle(hThread);
        }
    } else if (ulReason == DLL_PROCESS_DETACH) {
        gciv::LoaderApp::Instance().Shutdown(lpReserved != nullptr);
    }
    return TRUE;
}
