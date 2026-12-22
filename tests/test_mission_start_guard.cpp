#include "shared/mission_start_guard_policy.hpp"
#include <cassert>

int main() {
    using gciv::policy::MissionStartGuard;
    MissionStartGuard g;
    assert(!g.Block(1000, false, false));   // playing alone
    assert(!g.Block(2000, true, true));     // Host
    assert(g.Block(3000, true, false));     // Partner
    assert(g.Block(3100, false, false));    // network drop
    assert(g.Block(17999, false, false));
    assert(!g.Block(18000, false, false));  // really left: his own story again
    assert(!g.Block(18100, false, false));

    MissionStartGuard reloaded;             // new DLL, not connected yet
    reloaded.Restore(5000);
    assert(reloaded.Block(5050, false, false));
    assert(!reloaded.Block(5100, true, true)); // came back as Host
    MissionStartGuard wrap;
    wrap.Restore(0xFFFFFF00u);
    assert(wrap.Block(100, false, false));
}
