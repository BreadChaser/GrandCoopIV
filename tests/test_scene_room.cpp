#include "../src/shared/scene_room_policy.hpp"

#include <cassert>
#include <cstdio>

int main() {
    gciv::policy::SceneRoom r;
    char text[64];
    assert(gciv::policy::SceneRoom::Format(text, sizeof(text), 0xA21B9BAEu) < 64);
    assert(r.OnMessage(text + 5) && r.hostKey == 0xA21B9BAEu && !r.OnMessage("VDO:1:2"));
    assert(r.Tick(0, 1000) == 0 && r.Tick(0, 1100) == 0); // a cut
    assert(r.Tick(0, 1260) == 0xA21B9BAEu);
    assert(r.Tick(0, 1300) == 0 && r.Tick(0, 1800) == 0xA21B9BAEu); // it did not hold: again, not every frame
    assert(r.Tick(0xA21B9BAEu, 1900) == 0 && r.Tick(0, 2000) == 0); // found by itself
    gciv::policy::SceneRoom n; // Elizabeta's flat: "no room" is not 0
    n.OnMessage("VRM:B919B6F7");
    assert(n.Tick(0xFFFFFFFFu, 1000) == 0 && n.Tick(0xFFFFFFFFu, 1300) == 0xB919B6F7u);
    n.OnMessage("VRM:FFFFFFFF");
    assert(n.hostKey == 0);
    r.OnMessage("VRM:0");
    assert(r.Tick(0, 9000) == 0); // the scene is outside
    std::puts("scene room: OK");
}
