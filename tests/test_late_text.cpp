#include "../src/shared/late_text_policy.hpp"
#include <cassert>

int main() {
    gciv::policy::LateText t;
    std::string key;
    uint32_t ms = 0;
    assert(!t.Keep(false, "GO", 7000, 100) && !t.Take(false, 200, key, ms)); // no scene: shown at once
    assert(t.Keep(true, "OLD", 5000, 1000) && t.Keep(true, "GO", 7000, 2000));
    assert(!t.Take(true, 3000, key, ms));
    assert(t.Take(false, 6000, key, ms) && key == "GO" && ms == 7000);
    assert(!t.Take(false, 6100, key, ms)); // once
    assert(t.Keep(true, "GO", 7000, 1000) && !t.Take(false, 30000, key, ms)); // old news
    assert(t.Keep(true, "GO", 7000, 1000) && !t.Keep(false, "NEXT", 5000, 2000) && !t.Take(false, 2100, key, ms));
    assert(t.Keep(true, "GO", 7000, 1000));
    t.Clear();
    assert(!t.Take(false, 1100, key, ms));
}
