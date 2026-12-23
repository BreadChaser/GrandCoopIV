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

    // An announced room is only good near where it was announced.
    P::Announced a;
    a.Set(0xAB, 100.0f, 100.0f, 1000);
    assert(a.RoomAt(110.0f, 100.0f) == 0xAB && a.RoomAt(500.0f, 100.0f) == 0);
    assert(!a.Outdoors(9000));
    a.Set(0, 500.0f, 100.0f, 9000);
    assert(!a.Outdoors(9500) && a.Outdoors(10000));
    a.Set(0, 510.0f, 100.0f, 10500);
    assert(a.Outdoors(10600));                         // a repeat does not restart the clock

    // Copy binding.
    using A = P::CopyAction;
    assert(P::ForCopy(0, 0, 0xAB, false, 1.0f, 7) == A::Bind);
    assert(P::ForCopy(0xAB, 7, 0xAB, false, 1.0f, 7) == A::Keep);
    assert(P::ForCopy(0, 0, 0xAB, false, 6.0f, 7) == A::Keep);  // copy still walking over
    assert(P::ForCopy(0, 0, 0xAB, false, 1.0f, 0) == A::Keep);  // copy is outside the interior's bounds
    assert(P::ForCopy(0xAB, 7, 0, true, 1.0f, 0) == A::Clear);  // player went outdoors
    assert(P::ForCopy(0xAB, 7, 0, true, 1.0f, 7) == A::Clear);  // street inside another building's bounds
    assert(P::ForCopy(0xAB, 7, 0, false, 1.0f, 7) == A::Keep);  // doorway: not certain yet

    assert(P::ForCopy(0x79456A38, 0, 0, true, 1.0f, 7) == A::Keep); // outdoor key, no interior: leave it

    assert(a.Settle(A::Clear, 20000) == A::Keep && a.Settle(A::Clear, 20500) == A::Keep);
    assert(a.Settle(A::Bind, 20600) == A::Bind);             // the new room arrived: no flicker
    assert(a.Settle(A::Clear, 20700) == A::Keep && a.Settle(A::Clear, 21700) == A::Clear);

    // Own repair after a teleport.
    const P::OwnState me{7, 0, 1000, 0, 1000};
    assert(P::ShouldRepairOwn(me, 2000, 0xAB, 7, 2.5f, 0.3f));
    assert(!P::ShouldRepairOwn(me, 1500, 0xAB, 7, 2.5f, 0.3f));                      // give the game a second
    assert(!P::ShouldRepairOwn({7, 7, 1000, 0, 1000}, 5000, 0xAB, 7, 2.5f, 0.3f));   // already bound
    assert(!P::ShouldRepairOwn(me, 5000, 0xAB, 8, 2.5f, 0.3f));                      // another interior
    assert(!P::ShouldRepairOwn(me, 5000, 0xAB, 7, 12.0f, 0.3f));                     // out on the street
    assert(!P::ShouldRepairOwn(me, 5000, 0xAB, 7, 2.5f, 4.0f));                      // another floor
    assert(!P::ShouldRepairOwn({7, 0, 1000, 4000, 1000}, 5000, 0xAB, 7, 2.5f, 0.3f)); // just retried
    assert(!P::ShouldRepairOwn({0, 0, 1000, 0, 1000}, 5000, 0xAB, 7, 2.5f, 0.3f));   // outdoors
    assert(!P::ShouldRepairOwn({7, 0, 1000, 0, 0}, 5000, 0xAB, 7, 2.5f, 0.3f));      // never teleported
    assert(!P::ShouldRepairOwn({7, 0, 1000, 0, 1000}, 60000, 0xAB, 7, 2.5f, 0.3f));  // long ago
    P::OwnState host = me; // Elizabeta's flat: the script was placing the Host in the room at that moment
    host.missionPlacesMe = true;
    assert(!P::ShouldRepairOwn(host, 2000, 0xAB, 7, 2.5f, 0.3f));
    return 0;
}
