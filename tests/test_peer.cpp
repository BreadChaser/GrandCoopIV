#include "shared/protocol.hpp"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

static volatile sig_atomic_t g_running = 1;

void handleSignal(int) {
    g_running = 0;
}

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

    void sendHello(uint8_t episode = 0) {
        gciv::HelloPayload hello{};
        copyFixedString(hello.username, username_);
        hello.episode = episode;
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

int testPreferredHostJoin(uint16_t port) {
    UdpPeer partner("PeerPartner", false);
    UdpPeer host("PeerHost", false);
    if (!partner.open("127.0.0.1", port) || !host.open("127.0.0.1", port)) return 1;

    partner.sendHello(0);
    const bool waitedWithoutHost = waitFor({&partner}, [&]() {
        return partner.isWelcomed() && partner.hostPlayerId() == 0;
    }, 2000);
    host.sendHello(0);
    const bool learnedHost = waitFor({&host, &partner}, [&]() {
        return host.isWelcomed() && host.isHost() && partner.hostPlayerId() == host.playerId();
    }, 2000);
    std::printf("[%s] Partner receives a role update when the preferred host joins\n",
                waitedWithoutHost && learnedHost ? "PASS" : "FAIL");
    return waitedWithoutHost && learnedHost ? 0 : 1;
}

int runAutoSuite(uint16_t port, const std::string& payloadFilePath) {
    std::printf("=== Grand Coop IV Automated Protocol Test Suite (127.0.0.1:%u) ===\n",
                static_cast<unsigned>(port));

    UdpPeer host("PeerHost", false);
    UdpPeer partner("PeerPartner", false);
    if (!host.open("127.0.0.1", port) || !partner.open("127.0.0.1", port)) {
        std::fprintf(stderr, "Failed to open UDP sockets.\n");
        return 1;
    }

    int passed = 0;
    const int total = 12;
    auto report = [&](int num, const char* name, bool ok, const std::string& detail = "") {
        if (ok) {
            ++passed;
            std::printf("[PASS] %d/%d %s%s%s\n", num, total, name,
                        detail.empty() ? "" : " - ", detail.c_str());
        } else {
            std::printf("[FAIL] %d/%d %s%s%s\n", num, total, name,
                        detail.empty() ? "" : " - ", detail.c_str());
        }
        std::fflush(stdout);
    };

    // Test 1: Dual connection + Welcome + PlayerJoin roster sync + initial Host assignment
    {
        host.sendHello(0);
        bool hostOk = waitFor({&host}, [&]() { return host.isWelcomed() && host.isHost(); }, 2000);

        partner.sendHello(0);
        bool bothOk = hostOk && waitFor({&host, &partner}, [&]() {
            return partner.isWelcomed() &&
                   !partner.isHost() &&
                   partner.hostPlayerId() == host.playerId() &&
                   host.peers().count(partner.playerId()) == 1 &&
                   partner.peers().count(host.playerId()) == 1 &&
                   host.peers().at(partner.playerId()).username == "PeerPartner" &&
                   partner.peers().at(host.playerId()).username == "PeerHost";
        }, 2000);

        std::ostringstream detail;
        detail << "hostId=" << host.playerId() << " partnerId=" << partner.playerId();
        report(1, "Dual connection + Welcome + PlayerJoin + initial Host assignment", bothOk, detail.str());
        if (!bothOk) {
            host.sendDisconnect();
            partner.sendDisconnect();
            return 1;
        }
    }

    // Test 2: CharProfileSave + CharProfileReq persistence & broadcast
    {
        host.clearInbox();
        partner.clearInbox();

        gciv::CharProfilePayload save{};
        save.playerId = 0;
        save.enabled = 1;
        save.gender = 1;
        for (int i = 0; i < 11; ++i) {
            save.compDraw[i] = static_cast<uint8_t>(i + 1);
            save.compTex[i] = static_cast<uint8_t>((i * 2) % 5);
        }
        save.propDraw[0] = 3;
        save.propDraw[1] = 1;
        save.propDraw[2] = -1;
        save.propTex[0] = 2;
        save.propTex[1] = 0;
        save.propTex[2] = 0;

        partner.sendReliable(gciv::MsgType::CharProfileSave, &save, sizeof(save));

        auto matchesProfile = [&](const gciv::CharProfilePayload& got, uint32_t expectedId) {
            if (got.playerId != expectedId || got.enabled != 1 || got.gender != 1) return false;
            if (std::memcmp(got.compDraw, save.compDraw, sizeof(save.compDraw)) != 0) return false;
            if (std::memcmp(got.compTex, save.compTex, sizeof(save.compTex)) != 0) return false;
            if (std::memcmp(got.propDraw, save.propDraw, sizeof(save.propDraw)) != 0) return false;
            if (std::memcmp(got.propTex, save.propTex, sizeof(save.propTex)) != 0) return false;
            return true;
        };

        bool broadcastOk = waitFor({&host, &partner}, [&]() {
            return hasPacket<gciv::CharProfilePayload>(
                host, gciv::MsgType::CharProfileData,
                [&](const gciv::PacketHeader&, const gciv::CharProfilePayload& p) {
                    return matchesProfile(p, partner.playerId());
                });
        }, 2000);

        host.clearInbox();
        partner.clearInbox();
        partner.sendReliable(gciv::MsgType::CharProfileReq, nullptr, 0);
        host.sendReliable(gciv::MsgType::CharProfileReq, nullptr, 0);

        bool reqOk = waitFor({&host, &partner}, [&]() {
            bool selfLoaded = hasPacket<gciv::CharProfilePayload>(
                partner, gciv::MsgType::CharProfileData,
                [&](const gciv::PacketHeader&, const gciv::CharProfilePayload& p) {
                    return matchesProfile(p, 0);
                });
            bool peerLoaded = hasPacket<gciv::CharProfilePayload>(
                host, gciv::MsgType::CharProfileData,
                [&](const gciv::PacketHeader&, const gciv::CharProfilePayload& p) {
                    return matchesProfile(p, partner.playerId());
                });
            return selfLoaded && peerLoaded;
        }, 2000);

        report(2, "CharProfileSave + CharProfileReq persistence & broadcast",
               broadcastOk && reqOk);
    }

    // Test 3: WorldState + VehicleBatch + PedBatch Host -> Partner relay (+ Partner vehicle -> Host)
    {
        host.clearInbox();
        partner.clearInbox();

        gciv::WorldStatePayload ws{};
        ws.timestampMs = 1001;
        ws.weather = 4;
        ws.hour = 14;
        ws.minute = 30;
        ws.wantedLevel = 2;
        ws.episode = 0;
        ws.inMission = 1;
        ws.blipCount = 1;
        copyFixedString(ws.missionHint, "Three Leaf Clover");
        ws.blips[0] = {100.5f, -200.25f, 15.0f, 1, 3, 1, 0};
        host.sendUnreliable(gciv::MsgType::WorldState, &ws, sizeof(ws));

        gciv::VehicleBatchPayload vb{};
        vb.timestampMs = 1002;
        vb.count = 1;
        vb.isFullSnapshot = 1;
        vb.vehicles[0].netId = 1001;
        vb.vehicles[0].modelHash = 0x418FA142u;
        vb.vehicles[0].ownerPlayerId = 0;
        vb.vehicles[0].flags = gciv::VF_ENGINE_ON | gciv::VF_MISSION_CAR;
        vb.vehicles[0].seatCount = 4;
        vb.vehicles[0].posX = 50.0f;
        vb.vehicles[0].posY = 60.0f;
        vb.vehicles[0].posZ = 10.0f;
        vb.vehicles[0].qw = 1.0f;
        host.sendUnreliable(gciv::MsgType::VehicleBatch, &vb, sizeof(vb));

        gciv::PedBatchPayload pb{};
        pb.timestampMs = 1003;
        pb.count = 1;
        pb.isFullSnapshot = 1;
        pb.peds[0].netId = 2001;
        pb.peds[0].modelHash = 0x11223344u;
        pb.peds[0].flags = gciv::NPF_MISSION_PED | gciv::NPF_HOSTILE;
        pb.peds[0].health = 175;
        pb.peds[0].posX = 12.0f;
        pb.peds[0].posY = 34.0f;
        pb.peds[0].posZ = 5.0f;
        host.sendUnreliable(gciv::MsgType::PedBatch, &pb, sizeof(pb));

        // Also verify Partner-owned VehicleBatch relays to Host
        gciv::VehicleBatchPayload pvb{};
        pvb.timestampMs = 1004;
        pvb.count = 1;
        pvb.isFullSnapshot = 0;
        pvb.vehicles[0].netId = 3001;
        pvb.vehicles[0].modelHash = 0xDEADBEEFu;
        pvb.vehicles[0].ownerPlayerId = partner.playerId();
        pvb.vehicles[0].flags = gciv::VF_WINGMAN_CAR | gciv::VF_ENGINE_ON;
        pvb.vehicles[0].seatCount = 2;
        pvb.vehicles[0].posX = 77.0f;
        pvb.vehicles[0].posY = 88.0f;
        pvb.vehicles[0].posZ = 9.0f;
        pvb.vehicles[0].qw = 1.0f;
        partner.sendUnreliable(gciv::MsgType::VehicleBatch, &pvb, sizeof(pvb));

        bool ok = waitFor({&host, &partner}, [&]() {
            bool gotWs = hasPacket<gciv::WorldStatePayload>(
                partner, gciv::MsgType::WorldState,
                [](const gciv::PacketHeader&, const gciv::WorldStatePayload& got) {
                    return got.weather == 4 && got.hour == 14 && got.minute == 30 &&
                           got.wantedLevel == 2 && got.inMission == 1 && got.blipCount == 1 &&
                           readFixedString(got.missionHint) == "Three Leaf Clover";
                });
            bool gotVb = hasPacket<gciv::VehicleBatchPayload>(
                partner, gciv::MsgType::VehicleBatch,
                [](const gciv::PacketHeader&, const gciv::VehicleBatchPayload& got) {
                    return got.count == 1 && got.isFullSnapshot == 1 &&
                           got.vehicles[0].netId == 1001 && got.vehicles[0].modelHash == 0x418FA142u;
                });
            bool gotPb = hasPacket<gciv::PedBatchPayload>(
                partner, gciv::MsgType::PedBatch,
                [](const gciv::PacketHeader&, const gciv::PedBatchPayload& got) {
                    return got.count == 1 && got.peds[0].netId == 2001 && got.peds[0].health == 175;
                });
            bool gotPartnerVeh = hasPacket<gciv::VehicleBatchPayload>(
                host, gciv::MsgType::VehicleBatch,
                [&](const gciv::PacketHeader&, const gciv::VehicleBatchPayload& got) {
                    return got.count == 1 && got.isFullSnapshot == 0 &&
                           got.vehicles[0].netId == 3001 &&
                           got.vehicles[0].ownerPlayerId == partner.playerId();
                });
            return gotWs && gotVb && gotPb && gotPartnerVeh;
        }, 2000);

        report(3, "WorldState + VehicleBatch + PedBatch relay", ok);
    }

    // Test 4: EntityDamage + BulletShot Partner -> Host relay
    {
        host.clearInbox();
        partner.clearInbox();

        gciv::EntityDamagePayload dmg{};
        dmg.attackerPlayerId = 999; // Server must stamp authoritative partner ID
        dmg.targetNetId = 2001;
        dmg.weaponHash = 0x55667788u;
        dmg.damage = 45;
        dmg.isVehicle = 0;
        dmg.isHeadshot = 1;
        partner.sendReliable(gciv::MsgType::EntityDamage, &dmg, sizeof(dmg));

        gciv::BulletShotPayload shot{};
        shot.shooterPlayerId = 999; // Server must stamp authoritative partner ID
        shot.weaponHash = 0x55667788u;
        shot.fromX = 1.0f; shot.fromY = 2.0f; shot.fromZ = 3.0f;
        shot.toX = 10.0f; shot.toY = 20.0f; shot.toZ = 3.5f;
        partner.sendReliable(gciv::MsgType::BulletShot, &shot, sizeof(shot));

        bool ok = waitFor({&host, &partner}, [&]() {
            bool gotDmg = hasPacket<gciv::EntityDamagePayload>(
                host, gciv::MsgType::EntityDamage,
                [&](const gciv::PacketHeader&, const gciv::EntityDamagePayload& got) {
                    return got.attackerPlayerId == partner.playerId() &&
                           got.targetNetId == 2001 && got.damage == 45 && got.isHeadshot == 1;
                });
            bool gotShot = hasPacket<gciv::BulletShotPayload>(
                host, gciv::MsgType::BulletShot,
                [&](const gciv::PacketHeader&, const gciv::BulletShotPayload& got) {
                    return got.shooterPlayerId == partner.playerId() &&
                           got.weaponHash == 0x55667788u &&
                           std::fabs(got.toX - 10.0f) < 0.01f;
                });
            return gotDmg && gotShot;
        }, 2000);

        report(4, "EntityDamage + BulletShot Partner -> Host relay", ok);
    }

    // Test 5: CoopCmd::SpawnWingmanReq -> Host & WingmanReady -> Partner routing
    {
        host.clearInbox();
        partner.clearInbox();

        gciv::CoopCmdPayload req{};
        req.kind = static_cast<uint8_t>(gciv::CoopCmdKind::SpawnWingmanReq);
        req.targetPlayerId = 0;
        partner.sendReliable(gciv::MsgType::CoopCmd, &req, sizeof(req));

        bool gotReq = waitFor({&host, &partner}, [&]() {
            return hasPacket<gciv::CoopCmdPayload>(
                host, gciv::MsgType::CoopCmd,
                [&](const gciv::PacketHeader&, const gciv::CoopCmdPayload& got) {
                    return static_cast<gciv::CoopCmdKind>(got.kind) == gciv::CoopCmdKind::SpawnWingmanReq &&
                           got.targetPlayerId == partner.playerId();
                });
        }, 2000);

        gciv::CoopCmdPayload ready{};
        ready.kind = static_cast<uint8_t>(gciv::CoopCmdKind::WingmanReady);
        ready.targetPlayerId = partner.playerId();
        ready.netId = 4455;
        ready.x = 123.0f; ready.y = -456.0f; ready.z = 14.5f;
        copyFixedString(ready.text, "Sultan RS");
        host.sendReliable(gciv::MsgType::CoopCmd, &ready, sizeof(ready));

        bool gotReady = gotReq && waitFor({&host, &partner}, [&]() {
            return hasPacket<gciv::CoopCmdPayload>(
                partner, gciv::MsgType::CoopCmd,
                [&](const gciv::PacketHeader&, const gciv::CoopCmdPayload& got) {
                    return static_cast<gciv::CoopCmdKind>(got.kind) == gciv::CoopCmdKind::WingmanReady &&
                           got.targetPlayerId == partner.playerId() &&
                           got.netId == 4455 &&
                           readFixedString(got.text) == "Sultan RS";
                });
        }, 2000);

        report(5, "CoopCmd::SpawnWingmanReq -> Host & WingmanReady -> Partner", gotReady);
    }

    // Test 6: CutsceneEvent start & stop relay, including a delayed start after stop.
    {
        host.clearInbox();
        partner.clearInbox();

        gciv::CutsceneEventPayload startEv{};
        startEv.active = 1;
        startEv.hostInVehicle = 0;
        startEv.freeSeatIndex = -2;
        startEv.posX = 10.0f; startEv.posY = 20.0f; startEv.posZ = 5.0f;
        copyFixedString(startEv.cutsceneName, "romans_sorrow");
        host.sendReliable(gciv::MsgType::CutsceneEvent, &startEv, sizeof(startEv));

        gciv::CutsceneEventPayload stopEv{};
        stopEv.active = 0;
        stopEv.hostInVehicle = 1;
        stopEv.freeSeatIndex = 0;
        stopEv.hostVehNetId = 1001;
        stopEv.posX = 210.0f; stopEv.posY = -320.0f; stopEv.posZ = 18.0f;
        copyFixedString(stopEv.cutsceneName, "romans_sorrow");
        host.sendReliable(gciv::MsgType::CutsceneEvent, &stopEv, sizeof(stopEv));

        bool ok = waitFor({&host, &partner}, [&]() {
            bool gotStart = hasPacket<gciv::CutsceneEventPayload>(
                partner, gciv::MsgType::CutsceneEvent,
                [](const gciv::PacketHeader&, const gciv::CutsceneEventPayload& got) {
                    return got.active == 1 && readFixedString(got.cutsceneName) == "romans_sorrow";
                });
            bool gotStop = hasPacket<gciv::CutsceneEventPayload>(
                partner, gciv::MsgType::CutsceneEvent,
                [](const gciv::PacketHeader&, const gciv::CutsceneEventPayload& got) {
                    return got.active == 0 && got.hostInVehicle == 1 &&
                           got.freeSeatIndex == 0 && got.hostVehNetId == 1001;
                });
            return gotStart && gotStop;
        }, 2000);

        gciv::CutsceneEventPayload delayedStart = startEv;
        copyFixedString(delayedStart.cutsceneName, "delayed_scene");
        const gciv::PacketHeader delayedHeader{
            gciv::PROTO_MAGIC, gciv::PROTO_VERSION, static_cast<uint8_t>(gciv::MsgType::CutsceneEvent),
            gciv::FLAG_RELIABLE, 0, host.playerId()};
        uint8_t delayedPacket[sizeof(delayedHeader) + sizeof(delayedStart)];
        std::memcpy(delayedPacket, &delayedHeader, sizeof(delayedHeader));
        std::memcpy(delayedPacket + sizeof(delayedHeader), &delayedStart, sizeof(delayedStart));
        host.sendRawBytes(delayedPacket, sizeof(delayedPacket));
        const bool staleStartRelayed = waitFor({&host, &partner}, [&]() {
            return hasPacket<gciv::CutsceneEventPayload>(
                partner, gciv::MsgType::CutsceneEvent,
                [](const gciv::PacketHeader&, const gciv::CutsceneEventPayload& got) {
                    return got.active == 1 && readFixedString(got.cutsceneName) == "delayed_scene";
                });
        }, 200);

        report(6, "CutsceneEvent relays start and stop and rejects a delayed start", ok && !staleStartRelayed);
    }

    // Test 7: HostSwapReq (CLAIM then PASS) + RoleUpdate broadcast
    {
        host.clearInbox();
        partner.clearInbox();

        gciv::HostSwapReqPayload claim{};
        claim.mode = 0; // CLAIM
        partner.sendReliable(gciv::MsgType::HostSwapReq, &claim, sizeof(claim));

        bool claimOk = waitFor({&host, &partner}, [&]() {
            return partner.isHost() && !host.isHost() &&
                   host.hostPlayerId() == partner.playerId() &&
                   partner.hostPlayerId() == partner.playerId();
        }, 2000);

        host.clearInbox();
        partner.clearInbox();

        gciv::HostSwapReqPayload pass{};
        pass.mode = 1; // PASS
        partner.sendReliable(gciv::MsgType::HostSwapReq, &pass, sizeof(pass));

        bool passOk = claimOk && waitFor({&host, &partner}, [&]() {
            return host.isHost() && !partner.isHost() &&
                   host.hostPlayerId() == host.playerId() &&
                   partner.hostPlayerId() == host.playerId();
        }, 2000);

        report(7, "HostSwapReq (CLAIM then PASS) + RoleUpdate broadcast", claimOk && passOk);
    }

    // A delayed in-car snapshot cannot put the partner back in their old seat.
    {
        host.clearInbox();
        gciv::PlayerStatePayload inCar{};
        inCar.timestampMs = 1001;
        inCar.flags = gciv::PF_IN_VEHICLE;
        inCar.vehNetId = 42;
        inCar.seatIndex = 0;
        const uint32_t inCarSeq = partner.sendUnreliable(gciv::MsgType::PlayerState, &inCar, sizeof(inCar));
        const auto receivedState = [&](uint32_t timestamp) {
            return hasPacket<gciv::PlayerStatePayload>(
                host, gciv::MsgType::PlayerState,
                [&](const gciv::PacketHeader& hdr, const gciv::PlayerStatePayload& state) {
                    return hdr.senderId == partner.playerId() && state.playerId == partner.playerId() &&
                           state.timestampMs == timestamp;
                });
        };
        const bool seatRelayed = waitFor({&host, &partner}, [&]() { return receivedState(1001); }, 2000);

        gciv::PlayerStatePayload onFoot{};
        onFoot.timestampMs = 1002;
        onFoot.seatIndex = -2;
        partner.sendUnreliable(gciv::MsgType::PlayerState, &onFoot, sizeof(onFoot));
        const bool exitRelayed = waitFor({&host, &partner}, [&]() { return receivedState(1002); }, 2000);
        host.clearInbox();
        partner.sendUnreliableWithSeq(gciv::MsgType::PlayerState, &inCar, sizeof(inCar), inCarSeq);
        const bool staleRelayed = waitFor({&host, &partner}, [&]() { return receivedState(1001); }, 200);
        report(8, "PlayerState relay rejects a delayed seat snapshot", seatRelayed && exitRelayed && !staleRelayed);
    }

    // Route vehicle damage only to the current driver and retire the route on exit.
    {
        host.clearInbox();
        partner.clearInbox();
        gciv::PlayerStatePayload state{};
        state.flags = gciv::PF_IN_VEHICLE;
        state.vehNetId = 42;
        state.seatIndex = -1;
        auto update = [&](uint32_t stamp) {
            state.timestampMs = stamp;
            partner.sendUnreliable(gciv::MsgType::PlayerState, &state, sizeof(state));
            return waitFor({&host, &partner}, [&]() {
                return hasPacket<gciv::PlayerStatePayload>(host, gciv::MsgType::PlayerState,
                    [&](const gciv::PacketHeader&, const gciv::PlayerStatePayload& got) {
                        return got.timestampMs == stamp && got.playerId == partner.playerId();
                    });
            }, 2000);
        };
        auto received = [&](int amount, int timeout) {
            gciv::EntityDamagePayload dmg{};
            dmg.isVehicle = 1;
            dmg.targetNetId = 42;
            dmg.damage = amount;
            host.sendReliable(gciv::MsgType::EntityDamage, &dmg, sizeof(dmg));
            return waitFor({&host, &partner}, [&]() {
                return hasPacket<gciv::EntityDamagePayload>(partner, gciv::MsgType::EntityDamage,
                    [&](const gciv::PacketHeader& hdr, const gciv::EntityDamagePayload& got) {
                        return hdr.senderId == host.playerId() && got.attackerPlayerId == host.playerId()
                            && got.targetNetId == 42 && got.isVehicle && got.damage == amount;
                    });
            }, timeout);
        };
        const bool delivered = update(1003) && received(35, 2000);
        state.flags = 0;
        state.vehNetId = 0;
        state.seatIndex = -2;
        const bool retired = update(1004) && !received(36, 250);
        report(9, "Host vehicle damage reaches Partner driver only until exit", delivered && retired);
    }

    // A delayed sample must not bring a finished mission camera back.
    {
        host.clearInbox();
        partner.clearInbox();
        gciv::MissionCameraPayload pose{};
        pose.active = 1;
        pose.posX = 1221.5f;
        pose.posY = 84.1f;
        pose.posZ = 37.7f;
        pose.fov = 26.85f;
        auto sawView = [](const UdpPeer& peer, uint32_t sender, bool active, uint8_t episode = 0) {
            return hasPacket<gciv::MissionCameraPayload>(
                peer, gciv::MsgType::MissionCamera,
                [&](const gciv::PacketHeader& hdr, const gciv::MissionCameraPayload& received) {
                    return hdr.senderId == sender && received.active == active &&
                           received.episode == episode;
                });
        };

        partner.sendUnreliable(gciv::MsgType::MissionCamera, &pose, sizeof(pose));
        const bool sawPartnerView = waitFor({&host, &partner}, [&]() {
            return sawView(host, partner.playerId(), true);
        }, 200);
        const uint32_t poseSeq = host.sendUnreliable(gciv::MsgType::MissionCamera, &pose, sizeof(pose));
        const bool sawHostView = waitFor({&host, &partner}, [&]() {
            return sawView(partner, host.playerId(), true);
        }, 2000);
        gciv::MissionCameraPayload stop{};
        host.sendUnreliable(gciv::MsgType::MissionCamera, &stop, sizeof(stop));
        const bool sawStop = waitFor({&host, &partner}, [&]() {
            return sawView(partner, host.playerId(), false);
        }, 2000);
        partner.clearInbox();
        host.sendUnreliableWithSeq(gciv::MsgType::MissionCamera, &pose, sizeof(pose), poseSeq);
        const bool sawStaleView = waitFor({&host, &partner}, [&]() {
            return sawView(partner, host.playerId(), true);
        }, 200);
        // A new episode can load while the clients keep their UDP sessions.
        pose.episode = 2;
        host.sendUnreliable(gciv::MsgType::MissionCamera, &pose, sizeof(pose));
        const bool sawNewEpisode = waitFor({&host, &partner}, [&]() {
            return sawView(partner, host.playerId(), true, pose.episode);
        }, 1000);
        report(10, "MissionCamera allows live episode changes and rejects stale or non-host views",
               !sawPartnerView && sawHostView && sawStop && !sawStaleView && sawNewEpisode);
    }

    // Test 11: Disconnect failover (Host disconnects -> Partner automatically promoted)
    {
        uint32_t oldHostId = host.playerId();
        partner.clearInbox();

        host.sendDisconnect();
        host.closeSock();

        bool failoverOk = waitFor({&partner}, [&]() {
            bool sawLeave = hasPacket<gciv::PlayerLeavePayload>(
                partner, gciv::MsgType::PlayerLeave,
                [&](const gciv::PacketHeader&, const gciv::PlayerLeavePayload& pl) {
                    return pl.playerId == oldHostId;
                });
            return sawLeave && partner.isHost() && partner.hostPlayerId() == partner.playerId();
        }, 2000);

        report(11, "Disconnect failover (Host disconnect promotes Partner)", failoverOk);
    }

    // Test 12: Unconnected client payload streaming (manifest + chunked download + live file-watch notify)
    {
        partner.sendPing();

        std::vector<uint8_t> expectedBytes;
        uint64_t expectedHash = 0;
        bool hasDiskFile = false;
        if (!payloadFilePath.empty()) {
            std::ifstream in(payloadFilePath, std::ios::binary | std::ios::ate);
            if (in.is_open()) {
                std::streamoff sz = in.tellg();
                if (sz > 0) {
                    in.seekg(0, std::ios::beg);
                    expectedBytes.resize(static_cast<size_t>(sz));
                    if (in.read(reinterpret_cast<char*>(expectedBytes.data()), sz)) {
                        expectedHash = gciv::ComputeFnv1a64(expectedBytes.data(), expectedBytes.size());
                        hasDiskFile = true;
                    } else {
                        expectedBytes.clear();
                    }
                }
            }
        }

        UdpPeer loader("PayloadLoader", false);
        bool streamOk = loader.open("127.0.0.1", port);
        gciv::ClientManifestRespPayload manifest{};
        bool gotManifest = false;

        if (streamOk) {
            uint64_t deadline = nowMs() + 2000;
            uint64_t lastReqMs = 0;
            while (nowMs() < deadline && !gotManifest) {
                uint64_t now = nowMs();
                if (now - lastReqMs >= 200) {
                    lastReqMs = now;
                    gciv::ClientManifestReqPayload mreq{};
                    mreq.cachedHash = 0;
                    mreq.loaderAbiVersion = gciv::LOADER_ABI_VERSION;
                    mreq.reserved = 0;
                    loader.sendUnreliable(gciv::MsgType::ClientManifestReq, &mreq, sizeof(mreq));
                }
                loader.poll();
                partner.poll();
                partner.tick(now);

                for (const auto& pkt : loader.inbox()) {
                    if (static_cast<gciv::MsgType>(pkt.hdr.type) == gciv::MsgType::ClientManifestResp &&
                        pkt.payload.size() >= sizeof(gciv::ClientManifestRespPayload)) {
                        std::memcpy(&manifest, pkt.payload.data(), sizeof(manifest));
                        gotManifest = true;
                        break;
                    }
                }
                if (!gotManifest) {
                    usleep(5000);
                }
            }
        }

        uint32_t expectedChunks = (manifest.chunkSize > 0)
            ? static_cast<uint32_t>(
                  (static_cast<uint64_t>(manifest.totalBytes) + manifest.chunkSize - 1u) /
                  manifest.chunkSize)
            : 0;

        bool manifestOk = gotManifest &&
                          manifest.hasPayload == 1 &&
                          manifest.totalBytes > 0 &&
                          manifest.chunkSize == gciv::PAYLOAD_CHUNK_BYTES &&
                          manifest.totalChunks == expectedChunks &&
                          (!hasDiskFile ||
                           (manifest.totalBytes == expectedBytes.size() &&
                            manifest.payloadHash == expectedHash));

        bool downloadOk = false;
        uint32_t chunksGot = 0;
        uint64_t dlHash = 0;

        if (manifestOk) {
            loader.clearInbox();
            std::vector<uint8_t> assembled(manifest.totalBytes, 0);
            std::vector<uint8_t> received(manifest.totalChunks, 0);
            std::vector<uint64_t> lastReqTime(manifest.totalChunks, 0);

            uint32_t firstMissing = 0;
            uint64_t dlDeadline = nowMs() + 8000;
            uint64_t lastPingMs = nowMs();

            while (chunksGot < manifest.totalChunks && nowMs() < dlDeadline) {
                uint64_t now = nowMs();
                if (now - lastPingMs >= 1500) {
                    lastPingMs = now;
                    partner.sendPing();
                }

                // Sliding window: up to 4 bursts of 16 chunks (64 chunks) in flight
                int burstsSent = 0;
                uint32_t scan = firstMissing;
                while (scan < manifest.totalChunks && burstsSent < 4 &&
                       scan < firstMissing + 64) {
                    if (!received[scan] && (lastReqTime[scan] == 0 || now - lastReqTime[scan] >= 120)) {
                        gciv::ClientChunkReqPayload creq{};
                        creq.payloadHash = manifest.payloadHash;
                        creq.startChunk = scan;
                        creq.count = 16;
                        creq.reserved = 0;
                        loader.sendUnreliable(gciv::MsgType::ClientChunkReq, &creq, sizeof(creq));

                        uint32_t burstEnd = std::min<uint32_t>(scan + 16, manifest.totalChunks);
                        for (uint32_t k = scan; k < burstEnd; ++k) {
                            if (!received[k]) {
                                lastReqTime[k] = now;
                            }
                        }
                        scan = burstEnd;
                        ++burstsSent;
                    } else {
                        ++scan;
                    }
                }

                loader.poll();
                partner.poll();
                partner.tick(now);

                constexpr size_t kChunkHdrBytes = offsetof(gciv::ClientChunkDataPayload, data);
                for (const auto& pkt : loader.inbox()) {
                    if (static_cast<gciv::MsgType>(pkt.hdr.type) != gciv::MsgType::ClientChunkData) {
                        continue;
                    }
                    if (pkt.payload.size() < kChunkHdrBytes) {
                        continue;
                    }
                    gciv::ClientChunkDataPayload chunk{};
                    std::memcpy(&chunk, pkt.payload.data(), kChunkHdrBytes);
                    if (chunk.payloadHash != manifest.payloadHash ||
                        chunk.chunkIndex >= manifest.totalChunks ||
                        chunk.dataLen > gciv::PAYLOAD_CHUNK_BYTES ||
                        pkt.payload.size() < kChunkHdrBytes + chunk.dataLen) {
                        continue;
                    }
                    size_t offset = static_cast<size_t>(chunk.chunkIndex) * gciv::PAYLOAD_CHUNK_BYTES;
                    if (offset + chunk.dataLen > assembled.size()) {
                        continue;
                    }
                    if (!received[chunk.chunkIndex]) {
                        std::memcpy(assembled.data() + offset,
                                    pkt.payload.data() + kChunkHdrBytes,
                                    chunk.dataLen);
                        received[chunk.chunkIndex] = 1;
                        ++chunksGot;
                    }
                }
                loader.clearInbox();

                while (firstMissing < manifest.totalChunks && received[firstMissing]) {
                    ++firstMissing;
                }

                if (chunksGot < manifest.totalChunks) {
                    usleep(1000);
                }
            }

            if (chunksGot == manifest.totalChunks) {
                dlHash = gciv::ComputeFnv1a64(assembled.data(), assembled.size());
                downloadOk = (dlHash == manifest.payloadHash) &&
                             (!hasDiskFile || assembled == expectedBytes);
            }
        }

        loader.closeSock();

        bool hotReloadChecked = false;
        bool hotReloadOk = true;
        uint64_t newExpectedHash = 0;

        if (downloadOk && hasDiskFile && access(payloadFilePath.c_str(), W_OK) == 0 &&
            expectedBytes.size() > 32) {
            hotReloadChecked = true;
            hotReloadOk = false;

            partner.clearInbox();
            partner.sendPing();

            struct stat beforeSt{};
            bool hadBeforeStat = (stat(payloadFilePath.c_str(), &beforeSt) == 0);

            std::vector<uint8_t> modifiedBytes = expectedBytes;
            modifiedBytes[16] ^= 0x5Au;
            newExpectedHash = gciv::ComputeFnv1a64(modifiedBytes.data(), modifiedBytes.size());

            bool wroteOk = false;
            {
                std::ofstream out(payloadFilePath, std::ios::binary | std::ios::trunc);
                if (out.is_open()) {
                    out.write(reinterpret_cast<const char*>(modifiedBytes.data()),
                              static_cast<std::streamsize>(modifiedBytes.size()));
                    out.flush();
                    wroteOk = out.good();
                }
            }

            if (wroteOk) {
                struct stat afterSt{};
                time_t baseTime = (stat(payloadFilePath.c_str(), &afterSt) == 0)
                    ? afterSt.st_mtime
                    : (hadBeforeStat ? beforeSt.st_mtime : 0);
                if (hadBeforeStat && baseTime <= beforeSt.st_mtime) {
                    baseTime = beforeSt.st_mtime + 2;
                } else {
                    baseTime += 2;
                }
                struct utimbuf ub{};
                ub.actime = baseTime;
                ub.modtime = baseTime;
                utime(payloadFilePath.c_str(), &ub);

                hotReloadOk = waitFor({&partner}, [&]() {
                    return hasPacket<gciv::ClientUpdateNotifyPayload>(
                        partner, gciv::MsgType::ClientUpdateNotify,
                        [&](const gciv::PacketHeader& hdr, const gciv::ClientUpdateNotifyPayload& n) {
                            return (hdr.flags & gciv::FLAG_RELIABLE) != 0 &&
                                   n.newPayloadHash == newExpectedHash &&
                                   n.totalBytes == modifiedBytes.size() &&
                                   n.totalChunks == manifest.totalChunks;
                        });
                }, 4000);
            }
        }

        std::ostringstream detail;
        char hashBuf[32];
        std::snprintf(hashBuf, sizeof(hashBuf), "0x%016" PRIx64, manifest.payloadHash);
        detail << "bytes=" << manifest.totalBytes
               << " chunks=" << chunksGot << "/" << manifest.totalChunks
               << " hash=" << hashBuf;
        if (hotReloadChecked) {
            char newHashBuf[32];
            std::snprintf(newHashBuf, sizeof(newHashBuf), "0x%016" PRIx64, newExpectedHash);
            detail << " hotReload=" << (hotReloadOk ? "OK" : "FAIL")
                   << " newHash=" << newHashBuf;
        }
        report(12, "Client payload streaming (manifest + chunked download + live watch)",
               manifestOk && downloadOk && hotReloadOk, detail.str());
    }

    partner.sendDisconnect();
    partner.closeSock();

    std::printf("=== Result: %d/%d PASS ===\n", passed, total);
    return (passed == total) ? 0 : 1;
}

uint32_t parseHash(const std::string& token) {
    return static_cast<uint32_t>(std::strtoul(token.c_str(), nullptr, 0));
}

int runInteractive(const std::string& ip, uint16_t port, const std::string& username) {
    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    UdpPeer peer(username, true);
    if (!peer.open(ip, port)) {
        return 1;
    }

    std::printf("[Peer:%s] Connecting to %s:%u ...\n",
                username.c_str(), ip.c_str(), static_cast<unsigned>(port));
    std::printf("[Peer:%s] Commands: STATUS | POS <x> <y> <z> [hdg] [wep] | STOP_DRIVE | CHAR_SAVE |\n"
                "          WINGMAN_REQ | CLAIM_HOST | PASS_HOST | WORLD_HINT <text> |\n"
                "          DRIVE_VEH <modelHash> <x> <y> <z> <seats> |\n"
                "          CUTSCENE_START <name> | CUTSCENE_STOP <x> <y> <z> |\n"
                "          SWITCH_REGROUP <x> <y> <z> | QUIT\n",
                username.c_str());
    std::fflush(stdout);

    peer.sendHello(0);

    float posX = 0.0f, posY = 0.0f, posZ = 15.0f;
    float heading = 0.0f;
    uint32_t weaponId = 0;
    bool driving = false;
    uint32_t driveModel = 0;
    int8_t driveSeats = 4;
    uint32_t driveVehNetId = 9001;

    uint64_t lastStateMs = 0;
    uint64_t lastPingMs = 0;
    std::string stdinBuf;

    while (g_running) {
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(peer.fd(), &readSet);
        FD_SET(STDIN_FILENO, &readSet);
        int maxFd = std::max(peer.fd(), STDIN_FILENO);

        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 10000; // 10ms

        int ready = select(maxFd + 1, &readSet, nullptr, nullptr, &tv);
        if (ready > 0) {
            if (FD_ISSET(peer.fd(), &readSet)) {
                peer.poll();
            }
            if (FD_ISSET(STDIN_FILENO, &readSet)) {
                char chBuf[512];
                ssize_t n = read(STDIN_FILENO, chBuf, sizeof(chBuf));
                if (n <= 0) {
                    break; // EOF on stdin
                }
                stdinBuf.append(chBuf, static_cast<size_t>(n));
                size_t nl = std::string::npos;
                while ((nl = stdinBuf.find('\n')) != std::string::npos) {
                    std::string line = stdinBuf.substr(0, nl);
                    stdinBuf.erase(0, nl + 1);
                    if (!line.empty() && line.back() == '\r') {
                        line.pop_back();
                    }

                    std::istringstream iss(line);
                    std::string cmd;
                    if (!(iss >> cmd)) continue;
                    for (char& c : cmd) {
                        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                    }

                    if (cmd == "QUIT" || cmd == "EXIT") {
                        g_running = 0;
                        break;
                    } else if (cmd == "STATUS") {
                        std::printf("[Status] id=%u hostId=%u role=%s server='%s' pos=(%.1f,%.1f,%.1f) driving=%s peers=%zu\n",
                                    peer.playerId(), peer.hostPlayerId(),
                                    peer.isHost() ? "HOST" : "PARTNER",
                                    peer.serverName().c_str(),
                                    posX, posY, posZ,
                                    driving ? "yes" : "no",
                                    peer.peers().size());
                        for (const auto& kv : peer.peers()) {
                            std::printf("  - id=%u '%s' role=%s pos=(%.2f,%.2f,%.2f) hdg=%.1f\n",
                                        kv.second.playerId, kv.second.username.c_str(),
                                        kv.second.isHost ? "HOST" : "PARTNER",
                                        kv.second.posX, kv.second.posY, kv.second.posZ,
                                        kv.second.heading);
                        }
                    } else if (cmd == "POS") {
                        float x = posX, y = posY, z = posZ, h = heading;
                        uint32_t wep = weaponId;
                        if (iss >> x >> y >> z) {
                            iss >> h;
                            iss >> wep;
                            posX = x; posY = y; posZ = z; heading = h; weaponId = wep;
                            driving = false;
                            std::printf("[Cmd] On-foot pos=(%.2f,%.2f,%.2f) hdg=%.1f wep=%u\n",
                                        posX, posY, posZ, heading, weaponId);
                        }
                    } else if (cmd == "STOP_DRIVE") {
                        driving = false;
                        std::printf("[Cmd] Stopped driving (on-foot).\n");
                    } else if (cmd == "CHAR_SAVE") {
                        gciv::CharProfilePayload cp{};
                        cp.playerId = 0;
                        cp.enabled = 1;
                        cp.gender = 0;
                        cp.compDraw[0] = 1; cp.compDraw[1] = 2; cp.compDraw[2] = 1;
                        cp.compDraw[5] = 1; cp.compDraw[7] = 2;
                        cp.propDraw[0] = 0; cp.propDraw[1] = -1; cp.propDraw[2] = -1;
                        peer.sendReliable(gciv::MsgType::CharProfileSave, &cp, sizeof(cp));
                        std::printf("[Cmd] Sent CharProfileSave.\n");
                    } else if (cmd == "WINGMAN_REQ") {
                        gciv::CoopCmdPayload c{};
                        c.kind = static_cast<uint8_t>(gciv::CoopCmdKind::SpawnWingmanReq);
                        peer.sendReliable(gciv::MsgType::CoopCmd, &c, sizeof(c));
                        std::printf("[Cmd] Sent SpawnWingmanReq.\n");
                    } else if (cmd == "CLAIM_HOST") {
                        gciv::HostSwapReqPayload r{};
                        r.mode = 0;
                        peer.sendReliable(gciv::MsgType::HostSwapReq, &r, sizeof(r));
                        std::printf("[Cmd] Sent HostSwapReq(CLAIM).\n");
                    } else if (cmd == "PASS_HOST") {
                        gciv::HostSwapReqPayload r{};
                        r.mode = 1;
                        peer.sendReliable(gciv::MsgType::HostSwapReq, &r, sizeof(r));
                        std::printf("[Cmd] Sent HostSwapReq(PASS).\n");
                    } else if (cmd == "WORLD_HINT") {
                        std::string text;
                        std::getline(iss, text);
                        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
                            text.erase(text.begin());
                        }
                        gciv::WorldStatePayload ws{};
                        ws.timestampMs = static_cast<uint32_t>(nowMs() & 0xFFFFFFFFu);
                        ws.weather = 0;
                        ws.hour = 12;
                        ws.minute = 0;
                        ws.inMission = text.empty() ? 0 : 1;
                        copyFixedString(ws.missionHint, text);
                        peer.sendUnreliable(gciv::MsgType::WorldState, &ws, sizeof(ws));
                        std::printf("[Cmd] Sent WorldState missionHint='%s'.\n", text.c_str());
                    } else if (cmd == "DRIVE_VEH") {
                        std::string hashTok;
                        float x = 0.0f, y = 0.0f, z = 0.0f;
                        int seats = 4;
                        if (iss >> hashTok >> x >> y >> z >> seats) {
                            driveModel = parseHash(hashTok);
                            posX = x; posY = y; posZ = z;
                            driveSeats = static_cast<int8_t>(std::max(1, std::min(seats, 8)));
                            driving = true;
                            std::printf("[Cmd] Driving model=0x%X at (%.1f,%.1f,%.1f) seats=%d\n",
                                        driveModel, posX, posY, posZ, static_cast<int>(driveSeats));
                        } else {
                            std::printf("[Cmd] Usage: DRIVE_VEH <modelHash> <x> <y> <z> <seats>\n");
                        }
                    } else if (cmd == "CUTSCENE_START") {
                        std::string name;
                        std::getline(iss, name);
                        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front()))) {
                            name.erase(name.begin());
                        }
                        gciv::CutsceneEventPayload ev{};
                        ev.active = 1;
                        ev.hostInVehicle = driving ? 1 : 0;
                        ev.freeSeatIndex = driving ? 0 : -2;
                        ev.hostVehNetId = driving ? driveVehNetId : 0;
                        ev.posX = posX; ev.posY = posY; ev.posZ = posZ;
                        copyFixedString(ev.cutsceneName, name);
                        peer.sendReliable(gciv::MsgType::CutsceneEvent, &ev, sizeof(ev));
                        std::printf("[Cmd] Sent CutsceneEvent START '%s'.\n", name.c_str());
                    } else if (cmd == "CUTSCENE_STOP") {
                        float x = posX, y = posY, z = posZ;
                        iss >> x >> y >> z;
                        posX = x; posY = y; posZ = z;
                        gciv::CutsceneEventPayload ev{};
                        ev.active = 0;
                        ev.hostInVehicle = driving ? 1 : 0;
                        ev.freeSeatIndex = driving ? 0 : -2;
                        ev.hostVehNetId = driving ? driveVehNetId : 0;
                        ev.posX = posX; ev.posY = posY; ev.posZ = posZ;
                        peer.sendReliable(gciv::MsgType::CutsceneEvent, &ev, sizeof(ev));
                        std::printf("[Cmd] Sent CutsceneEvent STOP at (%.1f,%.1f,%.1f).\n",
                                    posX, posY, posZ);
                    } else if (cmd == "SWITCH_REGROUP") {
                        float x = posX, y = posY, z = posZ;
                        iss >> x >> y >> z;
                        gciv::CoopCmdPayload c{};
                        c.kind = static_cast<uint8_t>(gciv::CoopCmdKind::HostSwitchRegroup);
                        c.x = x; c.y = y; c.z = z;
                        peer.sendReliable(gciv::MsgType::CoopCmd, &c, sizeof(c));
                        std::printf("[Cmd] Sent HostSwitchRegroup to (%.1f,%.1f,%.1f).\n", x, y, z);
                    } else {
                        std::printf("[Cmd] Unknown command: %s\n", cmd.c_str());
                    }
                    std::fflush(stdout);
                }
            }
        }

        uint64_t now = nowMs();
        peer.poll();
        peer.tick(now);

        if (peer.isWelcomed()) {
            // 25 Hz PlayerState (+ VehicleBatch when driving)
            if (now - lastStateMs >= 40) {
                lastStateMs = now;
                gciv::PlayerStatePayload ps{};
                ps.playerId = peer.playerId();
                ps.timestampMs = static_cast<uint32_t>(now & 0xFFFFFFFFu);
                ps.modelHash = 0x6F0783F5u;
                ps.weaponHash = weaponId;
                ps.flags = driving ? gciv::PF_IN_VEHICLE : gciv::PF_NONE;
                ps.posX = posX;
                ps.posY = posY;
                ps.posZ = posZ;
                ps.heading = heading;
                ps.health = 200;
                ps.armor = 100;
                ps.vehNetId = driving ? driveVehNetId : 0;
                ps.seatIndex = driving ? -1 : 0;
                peer.sendUnreliable(gciv::MsgType::PlayerState, &ps, sizeof(ps));

                if (driving) {
                    gciv::VehicleBatchPayload vb{};
                    vb.timestampMs = static_cast<uint32_t>(now & 0xFFFFFFFFu);
                    vb.count = 1;
                    vb.isFullSnapshot = peer.isHost() ? 1 : 0;
                    vb.vehicles[0].netId = driveVehNetId;
                    vb.vehicles[0].modelHash = driveModel;
                    vb.vehicles[0].ownerPlayerId = peer.isHost() ? 0 : peer.playerId();
                    vb.vehicles[0].flags = gciv::VF_ENGINE_ON |
                                           (peer.isHost() ? gciv::VF_NONE : gciv::VF_WINGMAN_CAR);
                    vb.vehicles[0].seatCount = driveSeats;
                    vb.vehicles[0].posX = posX;
                    vb.vehicles[0].posY = posY;
                    vb.vehicles[0].posZ = posZ;
                    vb.vehicles[0].qw = 1.0f;
                    vb.vehicles[0].engineHealth = 1000.0f;
                    peer.sendUnreliable(gciv::MsgType::VehicleBatch, &vb, sizeof(vb));
                }
            }

            if (now - lastPingMs >= 2000) {
                lastPingMs = now;
                peer.sendPing();
            }
        }
    }

    peer.sendDisconnect();
    peer.closeSock();
    std::printf("[Peer:%s] Disconnected.\n", username.c_str());
    return 0;
}

// --- Fuzz suite: blast 150 malformed datagrams at a server, then prove it is
// still alive by completing a fresh Connect (Hello/Welcome) + Ping/Pong.
int runFuzzSuite(uint16_t port) {
    std::printf("=== Grand Coop IV Malformed-Packet Fuzz Suite (127.0.0.1:%u) ===\n",
                static_cast<unsigned>(port));

    UdpPeer fuzz("FuzzHost", false);
    if (!fuzz.open("127.0.0.1", port)) {
        std::fprintf(stderr, "Failed to open fuzz socket.\n");
        return 1;
    }

    fuzz.sendHello();
    if (!waitFor({&fuzz}, [&]() { return fuzz.isWelcomed(); }, 2500)) {
        std::fprintf(stderr, "Fuzz host never received Welcome.\n");
        fuzz.closeSock();
        return 1;
    }

    uint32_t rng = 0x9E3779B9u;
    auto nextRand = [&]() {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
    };

    std::vector<uint8_t> pkt;
    auto beginHeader = [&](uint32_t magic, uint16_t version, uint8_t type, uint32_t seq,
                           size_t payloadBytes) {
        pkt.assign(sizeof(gciv::PacketHeader) + payloadBytes, 0);
        gciv::PacketHeader hdr{};
        hdr.magic     = magic;
        hdr.version   = version;
        hdr.type      = type;
        hdr.flags     = 0;
        hdr.seq       = seq;
        hdr.senderId  = fuzz.playerId();
        std::memcpy(pkt.data(), &hdr, sizeof(hdr));
        return pkt.data() + sizeof(gciv::PacketHeader);
    };

    const uint32_t seqBase = 100000;
    for (uint32_t i = 0; i < 150; ++i) {
        const uint32_t cat = i % 13u;
        switch (cat) {
            case 0: // Empty datagram
                fuzz.sendRawBytes(nullptr, 0);
                break;
            case 1: { // Truncated header
                uint8_t shortBuf[8] = { 0x56, 0x49, 0x43, 0x47, 0x01, 0x00, 0x15, 0x00 };
                fuzz.sendRawBytes(shortBuf, sizeof(shortBuf));
                break;
            }
            case 2: // Bad magic
                beginHeader(0xDEADBEEFu, gciv::PROTO_VERSION, 22, seqBase + i, 8);
                fuzz.sendRawBytes(pkt.data(), pkt.size());
                break;
            case 3: // Bad version
                beginHeader(gciv::PROTO_MAGIC, 0xFFFFu, 22, seqBase + i, 8);
                fuzz.sendRawBytes(pkt.data(), pkt.size());
                break;
            case 4: // Unknown MsgType
                beginHeader(gciv::PROTO_MAGIC, gciv::PROTO_VERSION, 200, seqBase + i, 16);
                fuzz.sendRawBytes(pkt.data(), pkt.size());
                break;
            case 5: { // Oversized VehicleBatch count
                uint8_t* p = beginHeader(gciv::PROTO_MAGIC, gciv::PROTO_VERSION, 22,
                                         seqBase + i, sizeof(gciv::VehicleBatchPayload));
                gciv::VehicleBatchPayload vb{};
                vb.count = 0xFF;
                std::memcpy(p, &vb, sizeof(vb));
                fuzz.sendRawBytes(pkt.data(), pkt.size());
                break;
            }
            case 6: { // Oversized PedBatch count
                uint8_t* p = beginHeader(gciv::PROTO_MAGIC, gciv::PROTO_VERSION, 23,
                                         seqBase + i, sizeof(gciv::PedBatchPayload));
                gciv::PedBatchPayload pb{};
                pb.count = 0xFF;
                std::memcpy(p, &pb, sizeof(pb));
                fuzz.sendRawBytes(pkt.data(), pkt.size());
                break;
            }
            case 7: { // Oversized WorldState blip count
                uint8_t* p = beginHeader(gciv::PROTO_MAGIC, gciv::PROTO_VERSION, 21,
                                         seqBase + i, sizeof(gciv::WorldStatePayload));
                gciv::WorldStatePayload ws{};
                ws.blipCount = 0xFF;
                std::memcpy(p, &ws, sizeof(ws));
                fuzz.sendRawBytes(pkt.data(), pkt.size());
                break;
            }
            case 8: { // CutsceneEvent with non-printable name
                uint8_t* p = beginHeader(gciv::PROTO_MAGIC, gciv::PROTO_VERSION, 33,
                                         seqBase + i, sizeof(gciv::CutsceneEventPayload));
                gciv::CutsceneEventPayload ce{};
                ce.active = 1;
                std::memset(ce.cutsceneName, 0x01, sizeof(ce.cutsceneName));
                std::memcpy(p, &ce, sizeof(ce));
                fuzz.sendRawBytes(pkt.data(), pkt.size());
                break;
            }
            case 9: { // PlayerState with NaN coordinates
                uint8_t* p = beginHeader(gciv::PROTO_MAGIC, gciv::PROTO_VERSION, 20,
                                         seqBase + i, sizeof(gciv::PlayerStatePayload));
                gciv::PlayerStatePayload ps{};
                ps.playerId = fuzz.playerId();
                const float nan = std::numeric_limits<float>::quiet_NaN();
                ps.posX = nan; ps.posY = nan; ps.posZ = nan;
                std::memcpy(p, &ps, sizeof(ps));
                fuzz.sendRawBytes(pkt.data(), pkt.size());
                break;
            }
            case 10: { // Random garbage above a valid header
                uint8_t* p = beginHeader(gciv::PROTO_MAGIC, gciv::PROTO_VERSION, 50,
                                         seqBase + i, 64);
                for (size_t b = 0; b < 64; ++b) p[b] = static_cast<uint8_t>(nextRand());
                fuzz.sendRawBytes(pkt.data(), pkt.size());
                break;
            }
            case 11: { // payloadSize sentinel 0xFFFF
                uint8_t* p = beginHeader(gciv::PROTO_MAGIC, gciv::PROTO_VERSION, 22,
                                         seqBase + i, 8);
                p[0] = 0xFF; p[1] = 0xFF; p[2] = 0xFF; p[3] = 0xFF;
                p[4] = 0xFF; p[5] = 0xFF; p[6] = 0xFF; p[7] = 0xFF;
                fuzz.sendRawBytes(pkt.data(), pkt.size());
                break;
            }
            default: { // CoopCmd with an unterminated text buffer
                uint8_t* p = beginHeader(gciv::PROTO_MAGIC, gciv::PROTO_VERSION, 32,
                                         seqBase + i, sizeof(gciv::CoopCmdPayload));
                gciv::CoopCmdPayload cmd{};
                cmd.kind = static_cast<uint8_t>(gciv::CoopCmdKind::NotifyToast);
                std::memset(cmd.text, 'A', sizeof(cmd.text));
                std::memcpy(p, &cmd, sizeof(cmd));
                fuzz.sendRawBytes(pkt.data(), pkt.size());
                break;
            }
        }
    }
    fuzz.poll();
    fuzz.tick(nowMs());

    int passed = 0;
    const int total = 2;
    auto report = [&](int num, const char* name, bool ok) {
        if (ok) { ++passed; std::printf("[PASS] %d/%d %s\n", num, total, name); }
        else     { std::printf("[FAIL] %d/%d %s\n", num, total, name); }
        std::fflush(stdout);
    };

    // Server survived the blast: a fresh client can still Connect (Welcome).
    UdpPeer probe("FuzzProbe", false);
    bool probeUp = probe.open("127.0.0.1", port);
    bool welcomed = false;
    if (probeUp) {
        probe.sendHello();
        welcomed = waitFor({&probe}, [&]() { return probe.isWelcomed(); }, 3000);
    }
    report(1, "Server responsive after fuzz blast (Hello -> Welcome)", welcomed);

    // And it still relays a valid Ping -> Pong.
    bool pong = false;
    if (welcomed) {
        probe.clearInbox();
        probe.sendPing();
        pong = waitFor({&probe}, [&]() {
            return hasPacket<gciv::PingPayload>(
                probe, gciv::MsgType::Pong,
                [](const gciv::PacketHeader&, const gciv::PingPayload&) { return true; });
        }, 2000);
    }
    report(2, "Valid Ping -> Pong after fuzz blast", pong);

    probe.sendDisconnect();
    probe.closeSock();
    fuzz.sendDisconnect();
    fuzz.closeSock();

    std::printf("=== Fuzz Result: %d/%d PASS ===\n", passed, total);
    return (passed == total) ? 0 : 1;
}

void printUsage(const char* argv0) {
    std::fprintf(stderr,
                 "Usage:\n"
                 "  %s --auto-suite <port> [payloadFilePath | --payload-file <path>]\n"
                 "  %s --preferred-host-join <port>  (HostUsername=PeerHost, automatic assignment off)\n"
                 "  %s --fuzz <port>\n"
                 "  %s --interactive <ip> <port> <username>\n",
                 argv0, argv0, argv0, argv0);
}

} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    if (argc == 3 && std::string(argv[1]) == "--preferred-host-join") {
        const long port = std::strtol(argv[2], nullptr, 10);
        if (port < 1 || port > 65535) return 1;
        return testPreferredHostJoin(static_cast<uint16_t>(port));
    }

    if (argc >= 3 && std::string(argv[1]) == "--auto-suite") {
        long port = std::strtol(argv[2], nullptr, 10);
        if (port < 1 || port > 65535) {
            std::fprintf(stderr, "Invalid port: %s\n", argv[2]);
            return 1;
        }
        std::string payloadFile;
        if (argc >= 4) {
            if (std::string(argv[3]) == "--payload-file" && argc >= 5) {
                payloadFile = argv[4];
            } else {
                payloadFile = argv[3];
            }
        }
        return runAutoSuite(static_cast<uint16_t>(port), payloadFile);
    }

    if (argc >= 3 && std::string(argv[1]) == "--fuzz") {
        long port = std::strtol(argv[2], nullptr, 10);
        if (port < 1 || port > 65535) {
            std::fprintf(stderr, "Invalid port: %s\n", argv[2]);
            return 1;
        }
        return runFuzzSuite(static_cast<uint16_t>(port));
    }

    if (argc >= 5 && std::string(argv[1]) == "--interactive") {
        std::string ip = argv[2];
        long port = std::strtol(argv[3], nullptr, 10);
        std::string username = argv[4];
        if (port < 1 || port > 65535) {
            std::fprintf(stderr, "Invalid port: %s\n", argv[3]);
            return 1;
        }
        return runInteractive(ip, static_cast<uint16_t>(port), username);
    }

    printUsage(argv[0]);
    return 1;
}
