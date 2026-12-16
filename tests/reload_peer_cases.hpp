#pragma once

#include "udp_peer.hpp"

namespace {

bool rosterChanged(const UdpPeer& peer) {
    using gciv::MsgType;
    for (const auto& packet : peer.inbox()) {
        const auto type = static_cast<MsgType>(packet.hdr.type);
        if (type == MsgType::PlayerJoin || type == MsgType::PlayerLeave || type == MsgType::RoleUpdate) return true;
    }
    return false;
}

bool resumedAs(const UdpPeer& peer, uint32_t id, uint32_t host, uint32_t other) {
    using namespace gciv;
    return hasPacket<WelcomePayload>(peer, MsgType::Welcome, [&](auto&, const auto& w) {
        return w.playerId == id && w.hostPlayerId == host && w.isHost == (id == host) &&
               (w.reserved & reload::Resumed) && (w.reserved & reload::Support);
    }) && hasPacket<PlayerJoinPayload>(peer, MsgType::PlayerJoin, [&](auto&, const auto& p) {
        return p.playerId == other && p.reserved == reload::Snapshot;
    });
}

int testReload(uint16_t port) {
    using namespace gciv;
    auto check = [](bool result, const char* label) {
        std::printf("[%s] %s\n", result ? "PASS" : "FAIL", label);
        return result;
    };
    UdpPeer h("ReloadHost"), p("ReloadPartner"), h2(h.username()), p2(p.username());
    for (auto* peer : {&h, &p, &h2, &p2}) if (!peer->open("127.0.0.1", port)) return 1;
    h.sendHello();
    if (!waitFor({&h}, [&] { return h.isHost(); }, 1500)) return 1;
    p.sendHello();
    if (!check(waitFor({&h, &p}, [&] {
            return p.isWelcomed() && h.peers().count(p.playerId()) && p.peers().count(h.playerId()) &&
                hasPacket<WelcomePayload>(p, MsgType::Welcome, [](auto&, const auto& w) {
                    return w.maxPlayers == 2 && (w.reserved & reload::Support) && !(w.reserved & reload::Resumed);
                });
        }, 1500), "Legacy Hello and full two-player roster")) return 1;

    const auto host = h.playerId(), partner = p.playerId();
    CharProfilePayload profile{};
    profile.enabled = 1;
    profile.compDraw[2] = 7;
    p.sendReliable(MsgType::CharProfileSave, &profile, sizeof(profile));
    if (!waitFor({&h, &p}, [&] {
            return hasPacket<CharProfilePayload>(h, MsgType::CharProfileData, [&](auto&, const auto& cp) {
                return cp.playerId == partner && cp.compDraw[2] == 7;
            });
        }, 1500)) return 1;
    p.clearInbox();
    // Simulate UDP reordering. A premature Hello must not displace the live
    // Host, fill another seat or be ACKed before the reliable retry.
    h2.sendHello(0, h.nextSeq() + 1);
    if (waitFor({&p, &h2}, [&] { return h2.isWelcomed() || rosterChanged(p); }, 70)) return 1;
    h.beginReload();
    if (!check(waitFor({&p, &h2}, [&] { return resumedAs(h2, host, host, partner); }, 1500)
               && !rosterChanged(p), "Host resumes after reordered Hello without failover or roster churn")) return 1;
    h2.clearInbox();
    auto seq = p.beginReload();
    CoopCmdPayload event{};
    event.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
    event.targetPlayerId = partner;
    copyFixedString(event.text, "@SYS:TEST");
    h2.sendReliable(MsgType::CoopCmd, &event, sizeof(event));
    p2.sendHello(0, seq);
    if (!check(waitFor({&p2, &h2}, [&] {
            return resumedAs(p2, partner, host, host) &&
                hasPacket<CoopCmdPayload>(p2, MsgType::CoopCmd, [&](const auto& hdr, const auto& cmd) {
                    return hdr.senderId == host && readFixedString(cmd.text) == "@SYS:TEST";
                });
        }, 1500) && !rosterChanged(h2), "Partner resumes and receives reliable events from the gap")) return 1;

    p2.sendReliable(MsgType::CharProfileReq, nullptr, 0);
    PlayerStatePayload state{};
    state.timestampMs = 1234;
    p2.sendUnreliable(MsgType::PlayerState, &state, sizeof(state));
    if (!check(waitFor({&p2, &h2}, [&] {
            return hasPacket<CharProfilePayload>(p2, MsgType::CharProfileData, [](auto&, const auto& cp) {
                return !cp.playerId && cp.compDraw[2] == 7;
            }) && hasPacket<PlayerStatePayload>(h2, MsgType::PlayerState, [&](auto&, const auto& st) {
                return st.playerId == partner && st.timestampMs == 1234;
            });
        }, 1500) && !rosterChanged(h2), "Profile and player snapshots survive a port change")) return 1;

    h2.clearInbox();
    p2.clearInbox();
    seq = h2.beginReload();
    h2.sendHello(0, seq); // reuse the UDP port
    h2.sendUnreliableWithSeq(MsgType::Disconnect, reload::Reason, sizeof(reload::Reason), seq - 1);
    h2.sendPing();
    if (!check(waitFor({&p2, &h2}, [&] {
            return resumedAs(h2, host, host, partner) &&
                hasPacket<PingPayload>(h2, MsgType::Pong, [](auto&, auto&) { return true; });
        }, 1500) && !rosterChanged(p2), "Same-port resume ignores a delayed duplicate Disconnect")) return 1;
    h2.clearInbox();
    p2.clearInbox();
    auto hostSeq = h2.beginReload();
    auto partnerSeq = p2.beginReload();
    p2.sendHello(0, partnerSeq);
    h2.sendHello(0, hostSeq);
    if (!check(waitFor({&h2, &p2}, [&] {
        return resumedAs(h2, host, host, partner) && resumedAs(p2, partner, host, host) &&
            hasPacket<CoopCmdPayload>(h2, MsgType::CoopCmd, [&](const auto& hdr, const auto& cmd) {
                return !hdr.senderId && cmd.targetPlayerId == partner && readFixedString(cmd.text) == "@SYS:REPLAY";
            });
    }, 1500), "Both clients reload together, Partner returns first and Host receives replay request")) return 1;
    p2.clearInbox();
    h2.beginReload();
    if (!check(!waitFor({&p2}, [&] { return rosterChanged(p2); }, 300) &&
               waitFor({&p2}, [&] { return p2.isHost() && !p2.peers().count(host); }, reload::GraceMs + 500),
               "Failed swap expires and promotes the remaining player")) return 1;
    UdpPeer legacy(p2.username());
    if (!legacy.open("127.0.0.1", port)) return 1;
    p2.beginReload();
    legacy.sendHello();
    if (!check(waitFor({&legacy}, [&] {
        return legacy.isHost() && legacy.playerId() != partner &&
            hasPacket<WelcomePayload>(legacy, MsgType::Welcome, [](auto&, const auto& w) {
                return !(w.reserved & reload::Resumed);
            });
    }, 1500), "Legacy replacement joins normally without inheriting a session")) return 1;
    legacy.sendDisconnect();
    std::puts("Reload peer ALL PASS");
    return 0;
}

} // namespace
