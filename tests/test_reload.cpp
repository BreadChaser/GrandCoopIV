#include "shared/reload_policy.hpp"
#include <cassert>
#include <cstdio>

int main() {
    using namespace gciv;
    static_assert(sizeof(HelloPayload) == 36 && sizeof(WelcomePayload) == 60 && sizeof(PlayerJoinPayload) == 40);
    static_assert(!(SF_PLAYER_DAMAGE & (reload::Support | reload::Resumed)));
    HelloPayload hello{};
    assert(!reload::Marked(hello));
    reload::Mark(hello);
    assert(reload::Marked(hello));
    ++hello.reserved[2];
    assert(!reload::Marked(hello));
    const auto* reason = reinterpret_cast<const uint8_t*>(reload::Reason);
    assert(reload::IsReload(reason, 32));
    assert(!reload::IsReload(reason, 31));
    const uint8_t quit[32] = "Client disconnected";
    assert(!reload::IsReload(quit, 32));
    reload::Window w;
    assert(!w.Matches(0, 0, 1, 1, "Peer", "Peer"));
    w.Begin(100, 40);
    assert(w.Matches(5099, 41, 1, 1, "Peer", "Peer"));
    assert(!w.Matches(5100, 41, 1, 1, "Peer", "Peer"));
    assert(!w.Matches(101, 41, 1, 2, "Peer", "Peer"));
    assert(!w.Matches(101, 41, 1, 1, "Peer", "peer"));
    assert(!w.Matches(101, 41, 1, 1, "", ""));
    assert(!w.Matches(101, 40, 1, 1, "Peer", "Peer"));
    w.Begin(110, UINT32_MAX);
    assert(w.Matches(111, 0, 1, 1, "Peer", "Peer"));
    assert(reload::KeepDuringReload(MsgType::CoopCmd));
    assert(reload::KeepDuringReload(MsgType::ClientUpdateNotify));
    assert(!reload::KeepDuringReload(MsgType::PlayerLeave));
    assert(!reload::KeepDuringReload(MsgType::RoleUpdate));
    assert(!reload::KeepDuringReload(MsgType::CutsceneEvent));
    assert(reload::CanSwap(false, false, false, false));
    assert(!reload::CanSwap(true, false, false, false) && !reload::CanSwap(false, true, false, false));
    assert(!reload::CanSwap(false, false, true, false) && !reload::CanSwap(false, false, false, true));
    reload::Interiors interiors;
    assert(!interiors.Add(""));
    char longName[64]{};
    assert(!interiors.Add(std::string_view(longName, sizeof(longName))));
    for (unsigned i = 0; i < 64; ++i) assert(interiors.Add("Shipintro"));
    assert(!interiors.Add("overflow") && std::strcmp(interiors.names[63], "Shipintro") == 0);
    std::puts("Reload policy ALL PASS");
}
