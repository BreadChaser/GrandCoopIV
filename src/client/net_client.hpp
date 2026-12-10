#pragma once

#include "iv_hooks.hpp"
#include "../shared/protocol.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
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

    void Shutdown() {
        Disconnect(true);
        if (wsaReady_) {
            WSACleanup();
            wsaReady_ = false;
        }
    }

    bool Connect(const std::string& ip, uint16_t port, const std::string& username, uint8_t episode) {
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
        hostPlayerId_    = 0;
        isHost_          = false;
        serverName_.clear();
        nextSeq_         = 1;
        pendingReliable_.clear();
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
        state_          = NetState::Disconnected;
        localPlayerId_  = 0;
        hostPlayerId_   = 0;
        isHost_         = false;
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

    void SendUnreliable(MsgType type, const void* data, size_t len) {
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
        SendRaw(buf, sizeof(hdr) + len);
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

    void Poll(uint32_t nowMs, const PacketCallback& onPacket) {
        if (sock_ == INVALID_SOCKET || state_ == NetState::Disconnected) return;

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
                WelcomePayload w{};
                std::memcpy(&w, payload, sizeof(w));
                EnterCriticalSection(&sendCs_);
                state_         = NetState::Connected;
                localPlayerId_ = w.playerId;
                hostPlayerId_  = w.hostPlayerId;
                isHost_        = (w.isHost != 0) || (w.playerId == w.hostPlayerId);
                LeaveCriticalSection(&sendCs_);
                char nameBuf[49] = {};
                std::memcpy(nameBuf, w.serverName, 48);
                serverName_ = nameBuf;
                lastStatus_ = std::string("Connected (") + (isHost_ ? "Host" : "Partner") + ")";
                GCIV_LOG("NetClient: Welcome playerId=%u hostId=%u isHost=%d server='%s'",
                         localPlayerId_, hostPlayerId_, isHost_ ? 1 : 0, serverName_.c_str());
                if (onPacket) onPacket(hdr, payload, payloadLen);
                continue;
            }

            if (type == MsgType::RoleUpdate && payloadLen >= sizeof(RoleUpdatePayload)) {
                RoleUpdatePayload r{};
                std::memcpy(&r, payload, sizeof(r));
                hostPlayerId_ = r.hostPlayerId;
                isHost_       = (localPlayerId_ != 0 && hostPlayerId_ == localPlayerId_);
                lastStatus_   = std::string("Connected (") + (isHost_ ? "Host" : "Partner") + ")";
                if (onPacket) onPacket(hdr, payload, payloadLen);
                continue;
            }

            if (type == MsgType::Disconnect) {
                if (onPacket) onPacket(hdr, payload, payloadLen);
                Disconnect(false);
                lastStatus_ = "Disconnected by server";
                return;
            }

            if (onPacket) {
                onPacket(hdr, payload, payloadLen);
            }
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
                lastStatus_ = "Lost connection to server";
                return;
            }
        }
    }

    NetState GetState() const         { return state_; }
    bool     IsConnected() const      { return state_ == NetState::Connected; }
    bool     IsConnecting() const     { return state_ == NetState::Connecting; }
    bool     IsHost() const           { return state_ == NetState::Connected && isHost_; }
    uint32_t GetLocalPlayerId() const { return localPlayerId_; }
    uint32_t GetHostPlayerId() const  { return hostPlayerId_; }
    uint32_t GetPingMs() const        { return pingMs_; }
    const std::string& GetServerName() const { return serverName_; }
    const std::string& GetStatusText() const { return lastStatus_; }

private:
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
    uint32_t    localPlayerId_   = 0;
    uint32_t    hostPlayerId_    = 0;
    bool        isHost_          = false;
    std::atomic<uint32_t> nextSeq_{1};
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
