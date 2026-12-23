#pragma once

#include "iv_hooks.hpp"
#include "reload_handoff.hpp"
#include "../shared/deferred_gameplay_packets.hpp"
#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <utility>
#include <unordered_set>
#include <vector>

namespace gciv {

enum class NetState : uint8_t {
    Disconnected = 0,
    Connecting   = 1,
    Connected    = 2,
};

class NetClient {
public:
    using PacketCallback = std::function<void(const PacketHeader&, const uint8_t*, size_t)>;

    NetClient() {
        InitializeCriticalSection(&sendCs_);
    }
    ~NetClient() {
        Shutdown();
        DeleteCriticalSection(&sendCs_);
    }

    bool InitWinsock() {
        if (wsaReady_) return true;
        WSADATA wsa{};
        int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
        if (rc != 0) {
            GCIV_LOG("ERROR: WSAStartup failed (%d)", rc);
            return false;
        }
        wsaReady_ = true;
        return true;
    }

    bool CanResume() const { return IsConnected() && (features_ & reload::Support); }
    bool Resumed() const { return IsConnected() && (features_ & reload::Resumed); }

    // Called after the keepalive thread stops. A single sequence for every
    // copy lets a reused UDP port reject delayed duplicates after resume.
    void PrepareReload(reload::Handoff& handoff) const {
        handoff.playerId = localPlayerId_;
        handoff.helloSeq = nextSeq_.load() + 1u;
        handoff.savedMs = GetTickCount();
    }

    void Shutdown(bool reloadSession = false) {
        if (reloadSession && CanResume()) {
            SendUnreliable(MsgType::Disconnect, reload::Reason, sizeof(reload::Reason), 3);
        }
        Disconnect(!reloadSession);
        if (wsaReady_) {
            WSACleanup();
            wsaReady_ = false;
        }
    }

    bool Connect(const std::string& ip, uint16_t port, const std::string& username, uint8_t episode,
                 const reload::Handoff* handoff = nullptr) {
        if (!InitWinsock()) {
            lastStatus_ = "Winsock init failed";
            return false;
        }
        Disconnect(false);

        addrinfo hints{};
        hints.ai_family   = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        hints.ai_protocol = IPPROTO_UDP;

        char portStr[16] = {};
        std::snprintf(portStr, sizeof(portStr), "%u", static_cast<unsigned>(port));

        addrinfo* res = nullptr;
        int rc = getaddrinfo(ip.c_str(), portStr, &hints, &res);
        if (rc != 0 || !res) {
            lastStatus_ = "Cannot resolve " + ip;
            GCIV_LOG("NetClient: getaddrinfo failed for %s:%u (err=%d)", ip.c_str(), port, rc);
            return false;
        }

        EnterCriticalSection(&sendCs_);
        std::memset(&serverAddr_, 0, sizeof(serverAddr_));
        std::memcpy(&serverAddr_, res->ai_addr, std::min(sizeof(serverAddr_), static_cast<size_t>(res->ai_addrlen)));
        freeaddrinfo(res);

        sock_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock_ == INVALID_SOCKET) {
            LeaveCriticalSection(&sendCs_);
            lastStatus_ = "UDP socket creation failed";
            GCIV_LOG("NetClient: socket() failed (err=%d)", WSAGetLastError());
            return false;
        }

        u_long nonBlocking = 1;
        ioctlsocket(sock_, FIONBIO, &nonBlocking);

        // Increase socket buffers for smooth 20Hz world batches
        int bufSize = 262144;
        setsockopt(sock_, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));
        setsockopt(sock_, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));

        state_           = NetState::Connecting;
        localPlayerId_   = 0;
        serverName_.clear();
        resuming_ = handoff && handoff->playerId;
        nextSeq_         = resuming_ ? handoff->helloSeq : 1u;
        pendingReliable_.clear();
        deferredGameplay_.Clear();
        seenReliableSet_.clear();
        seenReliableOrder_.clear();
        pingMs_          = 0;

        uint32_t now = GetTickCount();
        connectStartMs_  = now;
        lastRecvMs_      = now;
        lastPingSentMs_  = now;
        lastPollMs_      = now;
        lastStatus_      = "Connecting to " + ip + ":" + std::to_string(port) + "...";
        LeaveCriticalSection(&sendCs_);

        HelloPayload hello{};
        std::strncpy(hello.username, username.c_str(), sizeof(hello.username) - 1);
        hello.episode = episode;
        if (resuming_) reload::Mark(hello);
        SendReliable(MsgType::Hello, &hello, sizeof(hello));

        GCIV_LOG("NetClient: Connecting to %s:%u as '%s' (ep=%u)", ip.c_str(), port, username.c_str(), episode);
        return true;
    }

    void Disconnect(bool notifyServer = true) {
        EnterCriticalSection(&sendCs_);
        if (sock_ != INVALID_SOCKET) {
            if (notifyServer && state_ == NetState::Connected) {
                const char reason[32] = "Client disconnected";
                LeaveCriticalSection(&sendCs_);
                SendUnreliable(MsgType::Disconnect, reason, sizeof(reason));
                EnterCriticalSection(&sendCs_);
            }
            if (sock_ != INVALID_SOCKET) {
                closesocket(sock_);
                sock_ = INVALID_SOCKET;
            }
        }
        bool wasActive = (state_ != NetState::Disconnected);
        if (notifyServer) left_ = true;
        state_          = NetState::Disconnected;
        localPlayerId_     = 0;
        features_          = 0;
        hostRole_          = {};
        pendingReliable_.clear();
        seenReliableSet_.clear();
        seenReliableOrder_.clear();
        LeaveCriticalSection(&sendCs_);
        if (wasActive) {
            lastStatus_ = "Disconnected";
            GCIV_LOG("NetClient: Disconnected");
        }
    }

    // Thread-safe heartbeat used while GTA IV's main thread is paused, dead,
    // or in a hospital respawn / loading screen so the server never drops us.
    void SendKeepaliveFromThread(uint32_t nowMs) {
        EnterCriticalSection(&sendCs_);
        if (sock_ != INVALID_SOCKET && state_ == NetState::Connected) {
            uint32_t sincePoll = nowMs - lastPollMs_;
            uint32_t sincePing = nowMs - lastPingSentMs_;
            if (sincePoll >= 1500 && sincePing >= 2000) {
                uint8_t buf[sizeof(PacketHeader) + sizeof(PingPayload)]{};
                PacketHeader hdr{};
                hdr.magic    = PROTO_MAGIC;
                hdr.version  = PROTO_VERSION;
                hdr.type     = static_cast<uint8_t>(MsgType::Ping);
                hdr.flags    = FLAG_NONE;
                hdr.seq      = nextSeq_++;
                hdr.senderId = localPlayerId_;
                PingPayload ping{ nowMs };
                std::memcpy(buf, &hdr, sizeof(hdr));
                std::memcpy(buf + sizeof(hdr), &ping, sizeof(ping));
                sendto(sock_, reinterpret_cast<const char*>(buf), static_cast<int>(sizeof(buf)), 0,
                       reinterpret_cast<const sockaddr*>(&serverAddr_), sizeof(serverAddr_));
                lastPingSentMs_ = nowMs;
            }
        }
        LeaveCriticalSection(&sendCs_);
    }

    template <typename T>
    void SendUnreliable(MsgType type, const T& payload) {
        SendUnreliable(type, &payload, sizeof(T));
    }

    void SendUnreliable(MsgType type, const void* data, size_t len, int copies = 1) {
        if (sock_ == INVALID_SOCKET || state_ == NetState::Disconnected) return;
        if (sizeof(PacketHeader) + len > static_cast<size_t>(MAX_PACKET_BYTES)) return;

        uint8_t buf[MAX_PACKET_BYTES];
        PacketHeader hdr{};
        hdr.magic    = PROTO_MAGIC;
        hdr.version  = PROTO_VERSION;
        hdr.type     = static_cast<uint8_t>(type);
        hdr.flags    = FLAG_NONE;
        hdr.seq      = nextSeq_++;
        hdr.senderId = localPlayerId_;

        std::memcpy(buf, &hdr, sizeof(hdr));
        if (data && len > 0) {
            std::memcpy(buf + sizeof(hdr), data, len);
        }
        for (int i = 0; i < copies; ++i) SendRaw(buf, sizeof(hdr) + len);
    }

    template <typename T>
    uint32_t SendReliable(MsgType type, const T& payload) {
        return SendReliable(type, &payload, sizeof(T));
    }

    uint32_t SendReliable(MsgType type, const void* data, size_t len) {
        if (sock_ == INVALID_SOCKET || state_ == NetState::Disconnected) return 0;
        if (sizeof(PacketHeader) + len > static_cast<size_t>(MAX_PACKET_BYTES)) return 0;

        uint32_t seq = nextSeq_++;
        PacketHeader hdr{};
        hdr.magic    = PROTO_MAGIC;
        hdr.version  = PROTO_VERSION;
        hdr.type     = static_cast<uint8_t>(type);
        hdr.flags    = FLAG_RELIABLE;
        hdr.seq      = seq;
        hdr.senderId = localPlayerId_;

        PendingPacket pkt;
        pkt.seq = seq;
        pkt.bytes.resize(sizeof(hdr) + len);
        std::memcpy(pkt.bytes.data(), &hdr, sizeof(hdr));
        if (data && len > 0) {
            std::memcpy(pkt.bytes.data() + sizeof(hdr), data, len);
        }
        pkt.lastSentMs = GetTickCount();
        pkt.retries    = 0;

        SendRaw(pkt.bytes.data(), pkt.bytes.size());
        pendingReliable_.push_back(std::move(pkt));
        return seq;
    }

    void Poll(uint32_t nowMs, const PacketCallback& onPacket, bool deferGameplay = false) {
        if (sock_ == INVALID_SOCKET || state_ == NetState::Disconnected) return;

        if (!deferGameplay && onPacket) {
            DeferredGameplayPackets::Packet packet;
            while (deferredGameplay_.Pop(packet)) {
                onPacket(packet.header, packet.payload.data(), packet.size);
            }
        }

        // If the game was paused, dead, or on a loading screen since our last Poll,
        // refresh lastRecvMs_ so we don't immediately self-timeout before reading pongs.
        if (lastPollMs_ != 0 && (nowMs - lastPollMs_) > 3000) {
            lastRecvMs_ = nowMs;
        }
        lastPollMs_ = nowMs;

        uint8_t buf[2048];
        for (int iter = 0; iter < 128; ++iter) {
            sockaddr_in from{};
            int fromLen = sizeof(from);
            int n = recvfrom(sock_, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                             reinterpret_cast<sockaddr*>(&from), &fromLen);
            if (n == SOCKET_ERROR) {
                int err = WSAGetLastError();
                if (err == WSAEWOULDBLOCK || err == WSAECONNRESET) break;
                break;
            }
            if (n < static_cast<int>(sizeof(PacketHeader))) continue;
            if (from.sin_family != AF_INET || from.sin_port != serverAddr_.sin_port ||
                from.sin_addr.s_addr != serverAddr_.sin_addr.s_addr) continue;

            PacketHeader hdr{};
            std::memcpy(&hdr, buf, sizeof(hdr));
            if (hdr.magic != PROTO_MAGIC || hdr.version != PROTO_VERSION) continue;

            lastRecvMs_ = nowMs;
            const uint8_t* payload = buf + sizeof(PacketHeader);
            size_t payloadLen = static_cast<size_t>(n) - sizeof(PacketHeader);
            MsgType type = static_cast<MsgType>(hdr.type);

            if (type == MsgType::Ack) {
                if (payloadLen >= sizeof(AckPayload)) {
                    AckPayload ack{};
                    std::memcpy(&ack, payload, sizeof(ack));
                    RemoveAcked(ack.ackSeq);
                }
                continue;
            }

            // A reliable event can overtake Welcome on the new socket.
            // Leave it unacknowledged until authority is known, then the
            // relay retry can apply it against the resumed roster.
            if (resuming_ && IsConnecting() && type != MsgType::Welcome &&
                type != MsgType::RoleUpdate && type != MsgType::Disconnect) continue;

            if ((hdr.flags & FLAG_RELIABLE) != 0) {
                SendAck(hdr.seq);
                if (IsDuplicateReliable(hdr.seq)) {
                    continue;
                }
            }

            if (type == MsgType::Pong) {
                if (payloadLen >= sizeof(PingPayload)) {
                    PingPayload pong{};
                    std::memcpy(&pong, payload, sizeof(pong));
                    uint32_t rtt = (nowMs >= pong.clientTimeMs) ? (nowMs - pong.clientTimeMs) : 0;
                    if (rtt < 10000) {
                        pingMs_ = (pingMs_ == 0) ? rtt : ((pingMs_ * 3 + rtt) / 4);
                    }
                }
                continue;
            }

            if (type == MsgType::Welcome && payloadLen >= sizeof(WelcomePayload)) {
                if (state_ != NetState::Connecting) continue;
                WelcomePayload w{};
                std::memcpy(&w, payload, sizeof(w));
                EnterCriticalSection(&sendCs_);
                hostRole_.NormalizeWelcome(hdr.seq, w);
                localPlayerId_ = w.playerId;
                features_ = w.reserved;
                state_ = NetState::Connected;
                LeaveCriticalSection(&sendCs_);
                char nameBuf[49] = {};
                std::memcpy(nameBuf, w.serverName, 48);
                serverName_ = nameBuf;
                lastStatus_ = std::string("Connected (") + (IsHost() ? "Host" : "Partner") + ")";
                GCIV_LOG("NetClient: Welcome playerId=%u hostId=%u isHost=%d server='%s'",
                         localPlayerId_, w.hostPlayerId, w.isHost, serverName_.c_str());
                Dispatch(hdr, reinterpret_cast<const uint8_t*>(&w), sizeof(w), onPacket, deferGameplay);
                continue;
            }

            if (type == MsgType::RoleUpdate && payloadLen >= sizeof(RoleUpdatePayload)) {
                RoleUpdatePayload r{};
                std::memcpy(&r, payload, sizeof(r));
                if (!hostRole_.AcceptRole(hdr.seq, r.hostPlayerId)) {
                    GCIV_LOG("NetClient: Ignoring stale out-of-order RoleUpdate seq=%u", hdr.seq);
                    continue;
                }
                if (!IsConnected()) continue;
                lastStatus_ = std::string("Connected (") + (IsHost() ? "Host" : "Partner") + ")";
                Dispatch(hdr, payload, payloadLen, onPacket, deferGameplay);
                continue;
            }

            if (type == MsgType::Disconnect) {
                if (!deferGameplay && onPacket) onPacket(hdr, payload, payloadLen);
                if (IsConnected()) lost_ = true; // else: it refused us
                Disconnect(false);
                lastStatus_ = lost_ ? "Lost connection to server - reconnecting" : "Disconnected by server";
                return;
            }

            Dispatch(hdr, payload, payloadLen, onPacket, deferGameplay);
        }

        // Reliable packet retry loop (150ms interval; guard unsigned wraparound against same-tick Connect/Send)
        for (auto it = pendingReliable_.begin(); it != pendingReliable_.end();) {
            if (nowMs >= it->lastSentMs && (nowMs - it->lastSentMs >= 150)) {
                if (it->retries >= 16) {
                    it = pendingReliable_.erase(it);
                    continue;
                }
                SendRaw(it->bytes.data(), it->bytes.size());
                it->lastSentMs = nowMs;
                ++it->retries;
            }
            ++it;
        }

        // Connection / keepalive watchdogs
        if (state_ == NetState::Connecting) {
            if (nowMs >= connectStartMs_ && (nowMs - connectStartMs_ >= 6000)) {
                GCIV_LOG("NetClient: Connection timed out");
                Disconnect(false);
                lastStatus_ = "Connection timed out";
                return;
            }
        } else if (state_ == NetState::Connected) {
            if (nowMs >= lastPingSentMs_ && (nowMs - lastPingSentMs_ >= 2000)) {
                PingPayload p{ nowMs };
                SendUnreliable(MsgType::Ping, p);
                EnterCriticalSection(&sendCs_);
                lastPingSentMs_ = nowMs;
                LeaveCriticalSection(&sendCs_);
            }
            if (nowMs >= lastRecvMs_ && (nowMs - lastRecvMs_ >= 45000)) {
                GCIV_LOG("NetClient: Server heartbeat timeout");
                Disconnect(false);
                lastStatus_ = "Lost connection to server - reconnecting";
                lost_ = true;
                return;
            }
        }
    }

    // True once after the connection broke off.
    bool TakeLost() { return std::exchange(lost_, false); }
    // True once after leaving on purpose.
    bool TakeLeft() { return std::exchange(left_, false); }
    // The address in use, as numbers: looking a name up while the internet is down would stop the game.
    std::string ServerAddress() const {
        const auto* ip = reinterpret_cast<const uint8_t*>(&serverAddr_.sin_addr);
        char text[20];
        std::snprintf(text, sizeof(text), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
        return text;
    }

    NetState GetState() const         { return state_; }
    bool     IsConnected() const      { return state_ == NetState::Connected; }
    bool     IsConnecting() const     { return state_ == NetState::Connecting; }
    bool     IsHost() const           { return IsConnected() && hostRole_.IsHost(localPlayerId_); }
    uint32_t GetLocalPlayerId() const { return localPlayerId_; }
    uint32_t GetHostPlayerId() const  { return hostRole_.HostPlayerId(); }
    uint32_t GetHostSinceSequence() const { return hostRole_.HostSinceSequence(); }
    uint32_t GetPingMs() const        { return pingMs_; }
    const std::string& GetServerName() const { return serverName_; }
    const std::string& GetStatusText() const { return lastStatus_; }

private:
    void Dispatch(const PacketHeader& hdr, const uint8_t* data, size_t len,
                  const PacketCallback& onPacket, bool deferGameplay) {
        if (!onPacket) return;
        const auto type = static_cast<MsgType>(hdr.type);
        if (!deferGameplay || type == MsgType::ClientUpdateNotify) {
            onPacket(hdr, data, len);
            return;
        }

        // Snapshots are replaced by the next update. Reliable story and roster
        // events must survive the pause because the server has received their ACK.
        if (deferredGameplay_.Push(hdr, data, len)) {
            GCIV_LOG("NetClient: Deferred gameplay queue full; discarding oldest event");
        }
    }

    struct PendingPacket {
        uint32_t             seq = 0;
        uint32_t             lastSentMs = 0;
        uint8_t              retries = 0;
        std::vector<uint8_t> bytes;
    };

    void SendRaw(const void* data, size_t len) {
        EnterCriticalSection(&sendCs_);
        if (sock_ != INVALID_SOCKET) {
            sendto(sock_, reinterpret_cast<const char*>(data), static_cast<int>(len), 0,
                   reinterpret_cast<const sockaddr*>(&serverAddr_), sizeof(serverAddr_));
        }
        LeaveCriticalSection(&sendCs_);
    }

    void SendAck(uint32_t seq) {
        AckPayload ack{ seq };
        SendUnreliable(MsgType::Ack, ack);
    }

    void RemoveAcked(uint32_t ackSeq) {
        pendingReliable_.erase(
            std::remove_if(pendingReliable_.begin(), pendingReliable_.end(),
                           [ackSeq](const PendingPacket& p) { return p.seq == ackSeq; }),
            pendingReliable_.end());
    }

    bool IsDuplicateReliable(uint32_t seq) {
        if (seenReliableSet_.find(seq) != seenReliableSet_.end()) {
            return true;
        }
        seenReliableSet_.insert(seq);
        seenReliableOrder_.push_back(seq);
        while (seenReliableOrder_.size() > 512) {
            seenReliableSet_.erase(seenReliableOrder_.front());
            seenReliableOrder_.pop_front();
        }
        return false;
    }

    bool        wsaReady_        = false;
    SOCKET      sock_            = INVALID_SOCKET;
    sockaddr_in serverAddr_{};

    NetState    state_           = NetState::Disconnected;
    bool        lost_            = false;
    bool        left_            = false;
    uint32_t    localPlayerId_   = 0;
    uint16_t    features_        = 0;
    bool        resuming_        = false;
    policy::HostRoleAuthority hostRole_;
    std::atomic<uint32_t> nextSeq_{1};
    DeferredGameplayPackets deferredGameplay_;
    uint32_t    pingMs_          = 0;
    uint32_t    connectStartMs_  = 0;
    uint32_t    lastRecvMs_      = 0;
    uint32_t    lastPingSentMs_  = 0;
    std::atomic<uint32_t> lastPollMs_{0};
    CRITICAL_SECTION sendCs_{};

    std::string serverName_;
    std::string lastStatus_      = "Offline";

    std::vector<PendingPacket>   pendingReliable_;
    std::unordered_set<uint32_t> seenReliableSet_;
    std::deque<uint32_t>         seenReliableOrder_;
};

} // namespace gciv
