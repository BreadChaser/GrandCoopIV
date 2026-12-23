#include "../src/shared/scene_room_policy.hpp"

#include <cassert>
#include <cstdio>

int main() {
    using R = gciv::policy::SceneRoom;
    const uint32_t a = R::Scene("EM_3"), b = R::Scene("DF_2");
    assert(a != b && a == R::Scene("em_3"));
    R r;
    char text[64];
    assert(R::Format(text, sizeof(text), 0xA21B9BAEu, a) < 64);
    assert(r.OnMessage(text + 5) && r.hostKey == 0xA21B9BAEu && !r.OnMessage("VDO:1:2"));
    assert(r.Tick(0, a, 1000) == 0 && r.Tick(0, a, 1100) == 0); // a cut
    assert(r.Tick(0, a, 1260) == 0xA21B9BAEu);
    assert(r.Tick(0, a, 1300) == 0 && r.Tick(0, a, 1800) == 0xA21B9BAEu); // it did not hold: again, not every frame
    assert(r.Tick(0xA21B9BAEu, a, 1900) == 0 && r.Tick(0, a, 2000) == 0); // found by itself
    // The Host is one scene ahead: his room is not for the scene still playing here, but it is kept for the next.
    R::Format(text, sizeof(text), 0x96135019u, b);
    r.OnMessage(text + 5);
    assert(r.Tick(0, a, 5000) == 0 && r.Tick(0, a, 6000) == 0);
    assert(r.Tick(0, b, 7000) == 0 && r.Tick(0, b, 7300) == 0x96135019u);
    // Elizabeta's flat: "no room" is not 0.
    R n;
    R::Format(text, sizeof(text), 0xB919B6F7u, a);
    n.OnMessage(text + 5);
    assert(n.Tick(0xFFFFFFFFu, a, 1000) == 0 && n.Tick(0xFFFFFFFFu, a, 1300) == 0xB919B6F7u);
    R::Format(text, sizeof(text), 0xFFFFFFFFu, a);
    n.OnMessage(text + 5);
    assert(n.hostKey == 0 && n.Tick(0, a, 9000) == 0); // the scene is outside
    std::puts("scene room: OK");
}
