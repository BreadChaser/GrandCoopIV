#include "../src/shared/room_share_policy.hpp"
#include <cassert>
#include <cstring>

int main() {
    using P = gciv::policy::RoomSharePolicy;
    char buf[32];
    P::Format(buf, sizeof(buf), 0x1A2B3C4Du);
    assert(std::strcmp(buf, "ROOM:1A2B3C4D") == 0);
    uint32_t key = 0;
    assert(P::Parse(buf, key) && key == 0x1A2B3C4Du);
    assert(P::Parse("ROOM:00000000", key) && key == 0);
    assert(!P::Parse("ROOMX", key) && !P::Parse("ROOM:zz", key) && !P::Parse("ROOM:12x", key));

    // Sender: settles 300 ms, then once; repeats every 5 s indoors, never outdoors.
    P::Sender s;
    assert(!s.Update(0, 1000));
    assert(s.Update(0, 1300));                  // first announcement (outdoors)
    assert(!s.Update(0, 9000));
    assert(!s.Update(0xAB, 9100));
    assert(!s.Update(0xAB, 9300));
    assert(s.Update(0xAB, 9400));
    assert(!s.Update(0xAB, 12000));
    assert(s.Update(0xAB, 14400));              // resend
    assert(!s.Update(0xCD, 14500) && !s.Update(0xAB, 14600) && !s.Update(0xAB, 14700));

    // Copy binding.
    using A = P::CopyAction;
    assert(P::ForCopy(0, 0xAB, 1.0f, 7) == A::Bind);
    assert(P::ForCopy(0xAB, 0xAB, 1.0f, 7) == A::Keep);
    assert(P::ForCopy(0, 0xAB, 6.0f, 7) == A::Keep);   // copy still walking over
    assert(P::ForCopy(0, 0xAB, 1.0f, 0) == A::Keep);   // copy is outside the interior's bounds
    assert(P::ForCopy(0xAB, 0, 1.0f, 0) == A::Clear);  // player went outdoors
    assert(P::ForCopy(0xAB, 0, 1.0f, 7) == A::Keep);   // no announcement can still be indoors (doorway)

    // Own repair after a teleport.
    assert(P::ShouldRepairOwn(7, 0, 1000, 0, 2000, 0xAB, 7, 4.0f));
    assert(!P::ShouldRepairOwn(7, 0, 1000, 0, 1500, 0xAB, 7, 4.0f));  // give the game a second
    assert(!P::ShouldRepairOwn(7, 7, 1000, 0, 5000, 0xAB, 7, 4.0f));  // already bound
    assert(!P::ShouldRepairOwn(7, 0, 1000, 0, 5000, 0xAB, 8, 4.0f));  // teammate in another interior
    assert(!P::ShouldRepairOwn(7, 0, 1000, 0, 5000, 0xAB, 7, 40.0f)); // teammate far away
    assert(!P::ShouldRepairOwn(7, 0, 1000, 4000, 5000, 0xAB, 7, 4.0f)); // retried 1 s ago
    assert(!P::ShouldRepairOwn(0, 0, 1000, 0, 5000, 0xAB, 7, 4.0f));  // outdoors
    return 0;
}
