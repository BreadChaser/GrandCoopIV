#pragma once

#include "shared/reload_policy.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

uint64_t nowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

template <size_t N>
void copyFixedString(char (&dst)[N], const std::string& src) {
    std::memset(dst, 0, N);
    if (N == 0) return;
    size_t n = std::min(src.size(), N - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

template <size_t N>
std::string readFixedString(const char (&src)[N]) {
    size_t len = 0;
    while (len < N && src[len] != '\0') {
        ++len;
    }
    return std::string(src, len);
}

struct PendingReliable {
    uint32_t seq = 0;
    std::vector<uint8_t> bytes;
    uint64_t lastSentMs = 0;
    int attempts = 0;
};

struct ReceivedPacket {
    gciv::PacketHeader hdr{};
    std::vector<uint8_t> payload;
};

struct PeerInfo {
    uint32_t playerId = 0;
    std::string username;
    bool isHost = false;
    uint8_t episode = 0;
    bool hasPos = false;
    float posX = 0.0f, posY = 0.0f, posZ = 0.0f, heading = 0.0f;
};

class UdpPeer {
public:
    static constexpr uint64_t RELIABLE_RETRY_MS = 150;
    static constexpr int RELIABLE_MAX_ATTEMPTS = 10;

    UdpPeer(std::string username, bool verboseLog = false)
        : username_(std::move(username)), verboseLog_(verboseLog) {}

    ~UdpPeer() {
        closeSock();
    }

    bool open(const std::string& ip, uint16_t port) {
        sock_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock_ < 0) {
            std::perror("socket");
            return false;
        }
        int flags = fcntl(sock_, F_GETFL, 0);
        if (flags >= 0) {
            fcntl(sock_, F_SETFL, flags | O_NONBLOCK);
        }
        int bufSize = 256 * 1024;
        setsockopt(sock_, SOL_SOCKET, SO_SNDBUF, &bufSize, sizeof(bufSize));
        setsockopt(sock_, SOL_SOCKET, SO_RCVBUF, &bufSize, sizeof(bufSize));

        std::memset(&serverAddr_, 0, sizeof(serverAddr_));
        serverAddr_.sin_family = AF_INET;
        serverAddr_.sin_port = htons(port);
        if (inet_pton(AF_INET, ip.c_str(), &serverAddr_.sin_addr) != 1) {
            std::fprintf(stderr, "[%s] Invalid IP address: %s\n", username_.c_str(), ip.c_str());
            closeSock();
            return false;
        }
        return true;
    }

    void closeSock() {
        if (sock_ >= 0) {
            close(sock_);
            sock_ = -1;
        }
    }

    int fd() const { return sock_; }
    const std::string& username() const { return username_; }
    bool isWelcomed() const { return welcomed_; }
    uint32_t playerId() const { return playerId_; }
    uint32_t hostPlayerId() const { return hostPlayerId_; }
    bool isHost() const { return welcomed_ && playerId_ != 0 && playerId_ == hostPlayerId_; }
    const std::string& serverName() const { return serverName_; }
    const std::map<uint32_t, PeerInfo>& peers() const { return peers_; }
    std::vector<ReceivedPacket>& inbox() { return inbox_; }
    const std::vector<ReceivedPacket>& inbox() const { return inbox_; }

    void clearInbox() { inbox_.clear(); }

    uint32_t beginReload() {
        auto seq = sendUnreliable(gciv::MsgType::Disconnect, gciv::reload::Reason, sizeof(gciv::reload::Reason));
        return seq + 1u;
    }

    uint32_t nextSeq() const { return nextSeq_; }

    void sendHello(uint8_t episode = 0, uint32_t resumeSeq = 0) {
        gciv::HelloPayload hello{};
        copyFixedString(hello.username, username_);
        hello.episode = episode;
        if (resumeSeq) {
            gciv::reload::Mark(hello);
            nextSeq_ = resumeSeq;
        }
        sendReliable(gciv::MsgType::Hello, &hello, sizeof(hello));
    }

    void sendDisconnect() {
        sendUnreliable(gciv::MsgType::Disconnect, nullptr, 0);
    }

    // Raw datagram pass-through for malformed and out-of-order traffic tests.
    void sendRawBytes(const uint8_t* data, size_t len) {
        sendRaw(data, len);
    }

    void sendPing() {
        gciv::PingPayload ping{};
        ping.clientTimeMs = static_cast<uint32_t>(nowMs() & 0xFFFFFFFFu);
        sendUnreliable(gciv::MsgType::Ping, &ping, sizeof(ping));
    }

    void sendReliable(gciv::MsgType type, const void* payload, size_t payloadLen) {
        if (sock_ < 0 || sizeof(gciv::PacketHeader) + payloadLen > static_cast<size_t>(gciv::MAX_PACKET_BYTES)) {
            return;
        }
        uint32_t seq = nextSeq_++;
        std::vector<uint8_t> pkt(sizeof(gciv::PacketHeader) + payloadLen);

        gciv::PacketHeader hdr{};
        hdr.magic = gciv::PROTO_MAGIC;
        hdr.version = gciv::PROTO_VERSION;
        hdr.type = static_cast<uint8_t>(type);
        hdr.flags = gciv::FLAG_RELIABLE;
        hdr.seq = seq;
        hdr.senderId = playerId_;

        std::memcpy(pkt.data(), &hdr, sizeof(hdr));
        if (payload && payloadLen > 0) {
            std::memcpy(pkt.data() + sizeof(hdr), payload, payloadLen);
        }

        sendRaw(pkt.data(), pkt.size());

        PendingReliable p;
        p.seq = seq;
        p.bytes = std::move(pkt);
        p.lastSentMs = nowMs();
        p.attempts = 1;
        pendingReliable_.push_back(std::move(p));
    }

    uint32_t sendUnreliable(gciv::MsgType type, const void* payload, size_t payloadLen) {
        const uint32_t seq = nextSeq_++;
        sendUnreliableWithSeq(type, payload, payloadLen, seq);
        return seq;
    }

    void sendUnreliableWithSeq(gciv::MsgType type, const void* payload, size_t payloadLen, uint32_t seq) {
        if (sock_ < 0 || sizeof(gciv::PacketHeader) + payloadLen > static_cast<size_t>(gciv::MAX_PACKET_BYTES)) {
            return;
        }
        uint8_t pkt[gciv::MAX_PACKET_BYTES];
        gciv::PacketHeader hdr{};
        hdr.magic = gciv::PROTO_MAGIC;
        hdr.version = gciv::PROTO_VERSION;
        hdr.type = static_cast<uint8_t>(type);
        hdr.flags = gciv::FLAG_NONE;
        hdr.seq = seq;
        hdr.senderId = playerId_;

        std::memcpy(pkt, &hdr, sizeof(hdr));
        if (payload && payloadLen > 0) {
            std::memcpy(pkt + sizeof(hdr), payload, payloadLen);
        }
        sendRaw(pkt, sizeof(hdr) + payloadLen);
    }

    void poll() {
        if (sock_ < 0) return;
        uint8_t buf[gciv::MAX_PACKET_BYTES + 64];
        for (;;) {
            sockaddr_in from{};
            socklen_t fromLen = sizeof(from);
            ssize_t n = recvfrom(sock_, buf, sizeof(buf), 0,
                                 reinterpret_cast<sockaddr*>(&from), &fromLen);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                break;
            }
            if (n < static_cast<ssize_t>(sizeof(gciv::PacketHeader))) continue;

            gciv::PacketHeader hdr{};
            std::memcpy(&hdr, buf, sizeof(hdr));
            if (hdr.magic != gciv::PROTO_MAGIC || hdr.version != gciv::PROTO_VERSION) {
                continue;
            }

            const uint8_t* payload = buf + sizeof(gciv::PacketHeader);
            size_t payloadLen = static_cast<size_t>(n) - sizeof(gciv::PacketHeader);
            auto msgType = static_cast<gciv::MsgType>(hdr.type);

            if (msgType == gciv::MsgType::Ack) {
                if (payloadLen >= sizeof(gciv::AckPayload)) {
                    gciv::AckPayload ack{};
                    std::memcpy(&ack, payload, sizeof(ack));
                    pendingReliable_.erase(
                        std::remove_if(pendingReliable_.begin(), pendingReliable_.end(),
                                       [&](const PendingReliable& p) { return p.seq == ack.ackSeq; }),
                        pendingReliable_.end());
                }
                continue;
            }

            if ((hdr.flags & gciv::FLAG_RELIABLE) != 0) {
                gciv::AckPayload ack{};
                ack.ackSeq = hdr.seq;
                sendUnreliable(gciv::MsgType::Ack, &ack, sizeof(ack));
                if (!recordReliableSeq(hdr.seq)) {
                    continue; // Duplicate reliable packet
                }
            }

            processIncoming(hdr, payload, payloadLen);
        }
    }

    void tick(uint64_t now) {
        if (sock_ < 0) return;
        for (auto it = pendingReliable_.begin(); it != pendingReliable_.end();) {
            if (now - it->lastSentMs >= RELIABLE_RETRY_MS) {
                if (it->attempts >= RELIABLE_MAX_ATTEMPTS) {
                    it = pendingReliable_.erase(it);
                    continue;
                }
                sendRaw(it->bytes.data(), it->bytes.size());
                it->lastSentMs = now;
                it->attempts++;
            }
            ++it;
        }
    }

private:
    std::string username_;
    bool verboseLog_ = false;
    int sock_ = -1;
    sockaddr_in serverAddr_{};
    uint32_t nextSeq_ = 1;

    bool welcomed_ = false;
    uint32_t playerId_ = 0;
    uint32_t hostPlayerId_ = 0;
    std::string serverName_;
    std::map<uint32_t, PeerInfo> peers_;

    std::vector<PendingReliable> pendingReliable_;
    std::deque<uint32_t> seenSeqOrder_;
    std::unordered_set<uint32_t> seenSeqSet_;
    std::vector<ReceivedPacket> inbox_;

    void sendRaw(const uint8_t* data, size_t len) {
        if (sock_ < 0) return;
        sendto(sock_, data, len, 0,
               reinterpret_cast<const sockaddr*>(&serverAddr_), sizeof(serverAddr_));
    }

    bool recordReliableSeq(uint32_t seq) {
        if (seenSeqSet_.find(seq) != seenSeqSet_.end()) {
            return false;
        }
        seenSeqSet_.insert(seq);
        seenSeqOrder_.push_back(seq);
        while (seenSeqOrder_.size() > 256) {
            seenSeqSet_.erase(seenSeqOrder_.front());
            seenSeqOrder_.pop_front();
        }
        return true;
    }

    void processIncoming(const gciv::PacketHeader& hdr, const uint8_t* payload, size_t payloadLen) {
        auto type = static_cast<gciv::MsgType>(hdr.type);

        switch (type) {
            case gciv::MsgType::Welcome:
                if (payloadLen >= sizeof(gciv::WelcomePayload)) {
                    gciv::WelcomePayload w{};
                    std::memcpy(&w, payload, sizeof(w));
                    welcomed_ = true;
                    playerId_ = w.playerId;
                    hostPlayerId_ = w.hostPlayerId;
                    serverName_ = readFixedString(w.serverName);
                    if (verboseLog_) {
                        std::printf("[Peer:%s] Welcome: id=%u hostId=%u isHost=%u server='%s'\n",
                                    username_.c_str(), w.playerId, w.hostPlayerId,
                                    static_cast<unsigned>(w.isHost), serverName_.c_str());
                    }
                }
                break;

            case gciv::MsgType::PlayerJoin:
                if (payloadLen >= sizeof(gciv::PlayerJoinPayload)) {
                    gciv::PlayerJoinPayload pj{};
                    std::memcpy(&pj, payload, sizeof(pj));
                    PeerInfo info;
                    info.playerId = pj.playerId;
                    info.username = readFixedString(pj.username);
                    info.isHost = (pj.isHost != 0);
                    info.episode = pj.episode;
                    peers_[pj.playerId] = info;
                    if (verboseLog_) {
                        std::printf("[Peer:%s] PlayerJoin: '%s' (id=%u, host=%u)\n",
                                    username_.c_str(), info.username.c_str(),
                                    info.playerId, static_cast<unsigned>(pj.isHost));
                    }
                }
                break;

            case gciv::MsgType::PlayerLeave:
                if (payloadLen >= sizeof(gciv::PlayerLeavePayload)) {
                    gciv::PlayerLeavePayload pl{};
                    std::memcpy(&pl, payload, sizeof(pl));
                    peers_.erase(pl.playerId);
                    if (verboseLog_) {
                        std::printf("[Peer:%s] PlayerLeave: id=%u\n",
                                    username_.c_str(), pl.playerId);
                    }
                }
                break;

            case gciv::MsgType::RoleUpdate:
                if (payloadLen >= sizeof(gciv::RoleUpdatePayload)) {
                    gciv::RoleUpdatePayload ru{};
                    std::memcpy(&ru, payload, sizeof(ru));
                    hostPlayerId_ = ru.hostPlayerId;
                    for (auto& kv : peers_) {
                        kv.second.isHost = (kv.first == hostPlayerId_);
                    }
                    if (verboseLog_) {
                        std::printf("[Peer:%s] RoleUpdate: hostId=%u hostUser='%s' (amHost=%s)\n",
                                    username_.c_str(), ru.hostPlayerId,
                                    readFixedString(ru.hostUsername).c_str(),
                                    isHost() ? "yes" : "no");
                    }
                }
                break;

            case gciv::MsgType::PlayerState:
                if (payloadLen >= sizeof(gciv::PlayerStatePayload)) {
                    gciv::PlayerStatePayload ps{};
                    std::memcpy(&ps, payload, sizeof(ps));
                    auto it = peers_.find(ps.playerId);
                    if (it != peers_.end()) {
                        it->second.hasPos = true;
                        it->second.posX = ps.posX;
                        it->second.posY = ps.posY;
                        it->second.posZ = ps.posZ;
                        it->second.heading = ps.heading;
                    }
                }
                break;

            case gciv::MsgType::WorldState:
                if (verboseLog_ && payloadLen >= sizeof(gciv::WorldStatePayload)) {
                    gciv::WorldStatePayload ws{};
                    std::memcpy(&ws, payload, sizeof(ws));
                    std::printf("[Peer:%s] WorldState: weather=%u %02u:%02u wanted=%u mission=%u hint='%s' blips=%u\n",
                                username_.c_str(), static_cast<unsigned>(ws.weather),
                                static_cast<unsigned>(ws.hour), static_cast<unsigned>(ws.minute),
                                static_cast<unsigned>(ws.wantedLevel), static_cast<unsigned>(ws.inMission),
                                readFixedString(ws.missionHint).c_str(),
                                static_cast<unsigned>(ws.blipCount));
                }
                break;

            case gciv::MsgType::CoopCmd:
                if (verboseLog_ && payloadLen >= sizeof(gciv::CoopCmdPayload)) {
                    gciv::CoopCmdPayload cmd{};
                    std::memcpy(&cmd, payload, sizeof(cmd));
                    std::printf("[Peer:%s] CoopCmd: kind=%u target=%u netId=%u pos=(%.1f,%.1f,%.1f) text='%s'\n",
                                username_.c_str(), static_cast<unsigned>(cmd.kind),
                                cmd.targetPlayerId, cmd.netId, cmd.x, cmd.y, cmd.z,
                                readFixedString(cmd.text).c_str());
                }
                break;

            case gciv::MsgType::CutsceneEvent:
                if (verboseLog_ && payloadLen >= sizeof(gciv::CutsceneEventPayload)) {
                    gciv::CutsceneEventPayload ev{};
                    std::memcpy(&ev, payload, sizeof(ev));
                    std::printf("[Peer:%s] CutsceneEvent: active=%u name='%s' pos=(%.1f,%.1f,%.1f)\n",
                                username_.c_str(), static_cast<unsigned>(ev.active),
                                readFixedString(ev.cutsceneName).c_str(),
                                ev.posX, ev.posY, ev.posZ);
                }
                break;

            case gciv::MsgType::CharProfileData:
                if (verboseLog_ && payloadLen >= sizeof(gciv::CharProfilePayload)) {
                    gciv::CharProfilePayload cp{};
                    std::memcpy(&cp, payload, sizeof(cp));
                    std::printf("[Peer:%s] CharProfileData: playerId=%u enabled=%u gender=%u\n",
                                username_.c_str(), cp.playerId,
                                static_cast<unsigned>(cp.enabled),
                                static_cast<unsigned>(cp.gender));
                }
                break;

            case gciv::MsgType::BulletShot:
                if (verboseLog_ && payloadLen >= sizeof(gciv::BulletShotPayload)) {
                    gciv::BulletShotPayload bs{};
                    std::memcpy(&bs, payload, sizeof(bs));
                    std::printf("[Peer:%s] BulletShot: shooter=%u weapon=0x%X\n",
                                username_.c_str(), bs.shooterPlayerId, bs.weaponHash);
                }
                break;

            case gciv::MsgType::EntityDamage:
                if (verboseLog_ && payloadLen >= sizeof(gciv::EntityDamagePayload)) {
                    gciv::EntityDamagePayload dmg{};
                    std::memcpy(&dmg, payload, sizeof(dmg));
                    std::printf("[Peer:%s] EntityDamage: attacker=%u targetNet=%u dmg=%d veh=%u head=%u\n",
                                username_.c_str(), dmg.attackerPlayerId, dmg.targetNetId,
                                static_cast<int>(dmg.damage), static_cast<unsigned>(dmg.isVehicle),
                                static_cast<unsigned>(dmg.isHeadshot));
                }
                break;

            case gciv::MsgType::ClientManifestResp:
                if (verboseLog_ && payloadLen >= sizeof(gciv::ClientManifestRespPayload)) {
                    gciv::ClientManifestRespPayload resp{};
                    std::memcpy(&resp, payload, sizeof(resp));
                    std::printf("[Peer:%s] ClientManifestResp: has=%u bytes=%u chunks=%u hash=0x%016" PRIx64 " server='%s'\n",
                                username_.c_str(), static_cast<unsigned>(resp.hasPayload),
                                resp.totalBytes, resp.totalChunks, resp.payloadHash,
                                readFixedString(resp.serverName).c_str());
                }
                break;

            case gciv::MsgType::ClientUpdateNotify:
                if (verboseLog_ && payloadLen >= sizeof(gciv::ClientUpdateNotifyPayload)) {
                    gciv::ClientUpdateNotifyPayload notify{};
                    std::memcpy(&notify, payload, sizeof(notify));
                    std::printf("[Peer:%s] ClientUpdateNotify: newHash=0x%016" PRIx64 " bytes=%u chunks=%u\n",
                                username_.c_str(), notify.newPayloadHash,
                                notify.totalBytes, notify.totalChunks);
                }
                break;

            case gciv::MsgType::Disconnect:
                if (verboseLog_) {
                    std::printf("[Peer:%s] Server sent Disconnect.\n", username_.c_str());
                }
                break;

            default:
                break;
        }

        if (!verboseLog_) {
            ReceivedPacket rp;
            rp.hdr = hdr;
            rp.payload.assign(payload, payload + payloadLen);
            inbox_.push_back(std::move(rp));
        }
    }
};

bool waitFor(std::vector<UdpPeer*> peers, const std::function<bool()>& pred, uint64_t timeoutMs) {
    uint64_t deadline = nowMs() + timeoutMs;
    while (nowMs() < deadline) {
        uint64_t now = nowMs();
        for (UdpPeer* p : peers) {
            if (p) {
                p->poll();
                p->tick(now);
            }
        }
        if (pred()) {
            return true;
        }
        usleep(5000);
    }
    return pred();
}

template <typename PayloadT>
bool hasPacket(const UdpPeer& peer, gciv::MsgType type,
               const std::function<bool(const gciv::PacketHeader&, const PayloadT&)>& check) {
    for (const auto& pkt : peer.inbox()) {
        if (static_cast<gciv::MsgType>(pkt.hdr.type) != type) continue;
        if (pkt.payload.size() < sizeof(PayloadT)) continue;
        PayloadT data{};
        std::memcpy(&data, pkt.payload.data(), sizeof(PayloadT));
        if (check(pkt.hdr, data)) {
            return true;
        }
    }
    return false;
}

} // namespace
