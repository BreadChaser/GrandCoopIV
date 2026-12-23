#include "../src/shared/reconnect_policy.hpp"

#include <cassert>
#include <cstdio>

int main() {
    gciv::policy::Reconnect r;
    assert(!r.Due(100000)); // never connected, or left on purpose
    const uint32_t start = 0xFFFFF000u; // the clock wraps after 49 days
    r.Lost(start);
    uint32_t tries = 0, first = 0;
    for (uint32_t t = 0; t <= 60000; t += 100) {
        if (r.Due(start + t) && !tries++) first = t;
    }
    assert(first == 2000 && tries == 5); // 2, 7, 17, 32, 47 s
    r.Stop();
    assert(!r.Active() && !r.Due(start + 70000));
    r.Lost(start);
    for (uint32_t t = 0; t <= r.kGiveUpMs; t += 1000) r.Due(start + t);
    assert(!r.Active()); // the server is not coming back
    std::puts("reconnect: OK");
}
