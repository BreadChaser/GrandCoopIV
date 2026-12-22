#include "../src/shared/ped_room_policy.hpp"
#include <cassert>

int main() {
    using P = gciv::policy::PedRoomPolicy;
    assert(!P::Start(50, false) && !P::Start(79, false));
    assert(P::Start(110, false));               // faustin3 after the jump
    assert(P::Start(70, true) && !P::Start(60, true));
    assert(P::CanGo(true, false, false, false, 300.0f));
    assert(!P::CanGo(true, false, false, true, 100.0f) && P::CanGo(true, false, false, true, 200.0f)); // seen
    assert(!P::CanGo(false, false, false, false, 300.0f)); // mission and script peds
    assert(!P::CanGo(true, true, false, false, 300.0f));   // in a car
    assert(!P::CanGo(true, false, true, false, 300.0f));   // a player's copy or a synced ped
    assert(!P::CanGo(true, false, false, false, 40.0f));   // in view of either player
}
