#include "../src/shared/remote_protagonist_policy.hpp"

#include <cstdio>

int main() {
    using namespace gciv::policy;
    using P = RemoteProtagonistPolicy;
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok) { std::printf("FAIL %s\n", name); ++failures; }
    };

    for (int ep = 0; ep < 3; ++ep)
        check(P::Eligible(true, false, 7, 7, P::kPlayer, ep, ep), "same episode");
    check(!P::Eligible(false, false, 7, 7, P::kPlayer, 0, 0), "kill switch");
    check(!P::Eligible(true, true, 7, 7, P::kPlayer, 0, 0), "local Host");
    check(!P::Eligible(true, false, 0, 0, P::kPlayer, 0, 0), "unknown host");
    check(!P::Eligible(true, false, 8, 7, P::kPlayer, 0, 0), "former Host");
    check(!P::Eligible(true, false, 7, 7, 123, 0, 0), "non-player model");
    for (int local = -1; local <= 2; ++local)
        for (int remote = 0; remote <= 2; ++remote)
            check(P::Eligible(true, false, 7, 7, P::kPlayer, local, remote) == (local == remote),
                  "unknown or mismatched Niko, Johnny and Luis episodes fall back");
    check(!P::Eligible(true, false, 7, 7, P::kPlayer, 3, 3), "bad episode");
    check(P::CanSpawnWhileSeated(false, false) && !P::CanSpawnWhileSeated(true, false) &&
          P::CanSpawnWhileSeated(true, true), "seated Partner may reuse but never construct a player");
    P::Group group{};
    group.owner = 1234;
    group.type = 2;
    group.index = 1;
    group.flags = 1;
    for (auto& member : group.members) member.networkId = -1;
    check(P::CanSetGroup(-1, 0xff, group, 1234), "unused group for slot one");
    check(!P::CanSetGroup(0, 0xff, group, 1234) && !P::CanSetGroup(-1, 0, group, 1234) &&
          !P::CanSetGroup(-1, 0xff, group, 1235), "never replace local or unrelated groups");
    group.index = 0;
    check(!P::CanSetGroup(-1, 0xff, group, 1234), "refuse local group even if empty");
    group.index = 1;
    group.type = 1;
    check(!P::CanSetGroup(-1, 0xff, group, 1234), "refuse non-player group");
    group.type = 2;
    group.members[2].networkId = 0;
    check(!P::CanSetGroup(-1, 0xff, group, 1234), "network follower reserves group");
    group.members[2].networkId = -1;
    group.members[7].ped = 123;
    check(!P::CanSetGroup(-1, 0xff, group, 1234), "never replace an existing leader");
    check(P::LeadsGroup(1, 1, 1, 123, group, 1234) && group.NoFollowers(), "solo player can return");
    group.members[6].ped = 321;
    check(!group.NoFollowers(), "never reuse a leader with a follower");
    group.members[6].ped = 0;
    group.members[0].networkId = 0;
    check(!group.NoFollowers(), "network-only follower also prevents reuse");
    group.members[0].networkId = -1;
    check(!P::LeadsGroup(1, 1, 0xff, 123, group, 1234) &&
          !P::LeadsGroup(1, -1, 1, 123, group, 1234) &&
          !P::LeadsGroup(1, 1, 1, 124, group, 1234), "missing group or wrong leader cannot drive");
    group.flags = 0;
    check(!P::LeadsGroup(1, 1, 1, 123, group, 1234), "group freed during playback");
    check(!P::CanCreateNpc(0x6F0783F5u) && !P::CanCreateNpc(0) && P::CanCreateNpc(123), "NPC guard");
    check(P::UsesRequestedSlot(0, -1, 0), "normal player factory");
    check(!P::UsesRequestedSlot(1, -1, 0) && !P::UsesRequestedSlot(0, 0, 0) &&
          !P::UsesRequestedSlot(0, -1, 0x12), "reject every forced local branch");
    check(P::CanBindPad(1, 2, 3, 3, 0x0101, true, false), "disabled remote controller");
    check(!P::CanBindPad(1, 1, 3, 3, 0x0101, true, false) &&
          !P::CanBindPad(1, 2, 3, 4, 0x0101, true, false) &&
          !P::CanBindPad(1, 2, 0, 0, 0x0101, true, false), "require a distinct player of the same type");
    check(!P::CanBindPad(1, 2, 3, 3, 0x0100, true, false) &&
          !P::CanBindPad(1, 2, 3, 3, 0x0001, true, false) &&
          !P::CanBindPad(1, 2, 3, 3, 0x0101, false, false) &&
          !P::CanBindPad(1, 2, 3, 3, 0x0101, true, true), "reject wrong flags or control ownership");
    check(P::RouteNeutralPad(2, 2, 20, 20, 10, 20, 2, 1), "verified remote uses the neutral pad");
    check(!P::RouteNeutralPad(1, 2, 10, 20, 10, 20, 2, 1) &&
          !P::RouteNeutralPad(2, 2, 20, 20, 20, 20, 2, 1) &&
          !P::RouteNeutralPad(2, 2, 20, 20, 10, 20, 2, 0), "never redirect the local player");
    check(!P::RouteNeutralPad(2, 0, 20, 20, 10, 20, 2, 1) &&
          !P::RouteNeutralPad(2, 3, 20, 20, 10, 20, 2, 1) &&
          !P::RouteNeutralPad(2, 2, 21, 20, 10, 20, 2, 1) &&
          !P::RouteNeutralPad(2, 2, 20, 20, 10, 21, 2, 1) &&
          !P::RouteNeutralPad(2, 2, 20, 20, 10, 20, 3, 1),
          "recycled handle, slot or broken reciprocal links retain CE routing");
    P::PadBinding binding{11, 20};
    check(!binding.DropStale(true) && binding.Accepts(11, 20) &&
          !binding.Accepts(12, 20) && !binding.Accepts(11, 21),
          "a live reservation survives a payload reload and rejects a second player");
    check(binding.DropStale(P::RouteNeutralPad(0, 0, 0, 20, 10, 0, 0, 0)) &&
          !binding.handle && !binding.owner && binding.Accepts(12, 30),
          "a save load can free the old handle and bind a new player");
    binding = {12, 30};
    check(binding.DropStale(P::RouteNeutralPad(3, 3, 31, 30, 10, 31, 3, 1)) &&
          !binding.handle && !binding.owner && !binding.DropStale(false),
          "a recycled handle with another owner clears the reservation once");
    check(P::RemoteTaskReadsLocal(true, 10, 10) && !P::RemoteTaskReadsLocal(false, 10, 10) &&
          !P::RemoteTaskReadsLocal(true, 21, 10) && !P::RemoteTaskReadsLocal(true, 0, 0),
          "only local-pad reads nested inside the remote task are neutral");
    using Action = P::SlotAction;
    P::Slots slots{};
    check(P::SelectSlot(slots, false, false, 0, -1, 0) == Action::Reject, "missing local player");
    slots[0] = 100;
    check(P::SelectSlot(slots, false, false, 0, -1, 0) == Action::Create, "empty second slot");
    check(P::SelectSlot(slots, true, true, 200, 0, 0) == Action::Reject, "lost parked player");
    check(P::Released(slots, true, false), "save loaded: our player is gone, make a new one");
    check(!P::Released(slots, true, true), "slot empty but the ped is still its player");
    check(!P::Released(slots, false, false), "nothing to release");
    check(P::Released(P::Slots{}, true, false), "gone while the save still loads, before the local player is back");
    slots[1] = 200;
    check(P::SelectSlot(slots, false, false, 0, -1, 0) == Action::Reject, "foreign player");
    check(P::SelectSlot(slots, true, false, 200, 0, 0) == Action::Reject, "still active");
    check(P::SelectSlot(slots, true, true, 201, 0, 0) == Action::Reject, "replaced player");
    check(!P::Released(slots, true, false), "slot in other hands is not released");
    check(P::SelectSlot(slots, true, true, 200, 0, 2) == Action::Reject, "episode changed");
    check(P::SelectSlot(slots, true, true, 200, 0, 0) == Action::Reuse, "reuse parked player");
    P::Reservation saved;
    check(!saved.Parse(nullptr, 42) && !saved.Parse("41 200 11 0", 42) &&
          !saved.Parse("42 200 11 3", 42) && !saved.Parse("42 200 11", 42) &&
          !saved.Parse("42 200 11 0 extra", 42), "ignore foreign and corrupt reload records");
    check(saved.Parse("42 200 11 0", 42) && saved.Matches(slots, 10, 11),
          "adopt the published player even if shutdown skipped parking");
    using Recovery = P::Recovery;
    check(saved.Inspect(nullptr, 0) == Recovery::Wait && saved.Inspect(&slots, -1) == Recovery::Wait,
          "defer recovery while table or episode is unavailable");
    slots[0] = 0;
    check(saved.Inspect(&slots, 0) == Recovery::Wait, "local slot still loading");
    slots[0] = 100;
    check(saved.Inspect(&slots, 0) == Recovery::Verify && saved.Inspect(&slots, 2) == Recovery::Verify,
          "verify and park even after an episode change");
    slots[1] = 0;
    check(saved.Inspect(&slots, 0) == Recovery::Discard, "engine released the slot");
    slots[1] = 200;
    check(!saved.Matches(slots, 11, 11) && !saved.Matches(slots, 10, 12),
          "never park the local player or a recycled handle");
    slots[1] = 201;
    check(saved.Inspect(&slots, 0) == Recovery::Discard && !saved.Matches(slots, 10, 11),
          "replacement info belongs to another player");
    slots[1] = 200;
    slots[31] = 300;
    check(P::SelectSlot(slots, true, true, 200, 0, 0) == Action::Reject, "other players present");
    check(P::Independent(0, 1, 10, 10, 11, 100, 200), "independent slot");
    check(!P::Independent(1, 1, 10, 10, 11, 100, 200), "local slot moved");
    check(!P::Independent(0, 0, 10, 10, 11, 100, 200), "unexpected slot");
    check(!P::Independent(0, 1, 10, 12, 11, 100, 200), "local ped replaced");
    check(!P::Independent(0, 1, 10, 10, 10, 100, 200), "local ped alias");
    check(!P::Independent(0, 1, 10, 10, 11, 100, 100), "shared info");
    check(!P::Independent(0, 1, 10, 10, 11, 100, 0), "missing info");
    check(P::ValidVariation(2, 1, 3, 2) && P::ValidVariation(0, 0, 1, 0), "valid components");
    check(!P::ValidVariation(0, 0, 0, 1) && !P::ValidVariation(3, 0, 3, 1) &&
          !P::ValidVariation(0, 1, 1, 1), "out-of-range components");

    HostWardrobe w;
    uint8_t draw[11]{}, tex[11]{};
    draw[0] = 7;
    draw[10] = 19;
    tex[10] = 3;
    char hex[WardrobeCodec::kHexLen + 3]{};
    WardrobeCodec::EncodeHex(draw, tex, hex);
    static_assert(10 + sizeof(hex) <= sizeof(gciv::CoopCmdPayload::text));
    check(!w.Receive(hex, 0, 0, 1, 4, 0) && !w.Receive(hex, 5, 7, 1, 4, 0), "authority");
    check(!w.Receive(hex, 7, 7, 4, 4, 0), "pre-switch message");
    check(w.Receive(hex, 7, 7, 1, 4, 0), "original HWRD format");
    check(w.Pending(7, 0, 0) && !w.Pending(7, 0, w.version) &&
          !w.Pending(8, 0, 0) && !w.Pending(7, 1, 0), "spawn, dedupe, owner and episode");
    check(!w.Receive(hex, 7, 7, 1, 3, 0) && !w.Receive("00", 7, 7, 1, 5, 0), "late, short");
    hex[44] = ':';
    hex[45] = '1';
    check(!w.Receive(hex, 7, 7, 1, 5, 0), "wrong episode tag");
    check(w.Receive(hex, 7, 7, 1, 5, 1) && w.Pending(7, 1, 1) && w.draw[0] == 7 &&
          w.draw[10] == 19 && w.tex[10] == 3, "new outfit, all eleven components");
    const auto version = w.version;
    check(w.Receive(hex, 7, 7, 1, 7, 1) && !w.Pending(7, 1, version), "heartbeat is not a change");
    hex[0] = '1';
    check(!w.Receive(hex, 7, 7, 1, 6, 1) && w.Receive(hex, 7, 7, 1, 8, 1) &&
          w.Pending(7, 1, version), "newer clothes win");
    check(w.Receive(hex, 9, 9, UINT32_MAX - 2, 1, 1) && w.Pending(9, 1, 0), "new Host, wrap");
    if (!failures) std::puts("test_remote_protagonist: ALL PASS");
    return failures != 0;
}
