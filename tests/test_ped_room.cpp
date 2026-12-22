#include "../src/shared/ped_room_policy.hpp"
#include <cassert>

int main() {
    using P = gciv::policy::PedRoomPolicy;
    assert(!P::Start(50, false, false) && !P::Start(79, false, false));
    assert(P::Start(110, false, false));               // faustin3 after the jump
    assert(P::Start(70, true, false) && !P::Start(60, true, false));
    assert(P::Start(70, false, true) && !P::Start(60, false, true)); // after a jump at once
    assert(P::Jumped(100, 80) && !P::Jumped(60, 60));
    assert(P::CanGo(true, false, false, false, false, 300.0f));
    assert(!P::CanGo(true, false, false, false, true, 100.0f) && P::CanGo(true, false, false, false, true, 200.0f)); // seen
    assert(!P::CanGo(false, false, false, false, false, 300.0f)); // mission and script peds
    assert(!P::CanGo(true, true, false, false, false, 300.0f));   // in a car
    assert(!P::CanGo(true, false, true, false, false, 300.0f));   // a player's copy or a synced ped
    assert(!P::CanGo(true, false, false, false, false, 40.0f));   // in view of either player
    assert(!P::CanGo(true, false, false, true, false, 300.0f));   // a cop on the chase
    assert(!P::Again(100, 90, 90) && P::Again(1000, 90, 90) && P::Again(100, 95, 90));
}
