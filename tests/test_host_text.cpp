#undef NDEBUG
#include "../src/shared/host_text_policy.hpp"

#include <cassert>
#include <vector>

using gciv::policy::HostTextTables;

int main() {
    std::map<uint32_t, std::string> engine;   // what the game has loaded
    std::vector<std::string> asked;
    HostTextTables tables;
    const auto tick = [&](uint32_t now) {
        tables.Tick(now, [&](uint32_t slot, const std::string& name) { return engine[slot] == name; },
                    [&](uint32_t, const std::string& name) { asked.push_back(name); });
    };

    tick(100);
    assert(asked.empty());

    tables.OnRequested(0, "JACOB1", 1000);
    tables.OnRequested(6, "LJ1AUD", 1000);
    tick(1300);
    assert(asked.empty());                    // still streaming in: no second request
    engine = {{0, "JACOB1"}, {6, "LJ1AUD"}};
    tick(3000);
    assert(asked.empty());

    engine[6] = "MF3AUD";                     // the Partner's own story took the slot
    tick(3100);
    assert(asked.empty());                    // checked a moment ago
    tick(3300);
    assert(asked.size() == 1 && asked[0] == "LJ1AUD");
    tick(3600);
    assert(asked.size() == 1);                // gives the request time
    tick(4400);
    assert(asked.size() == 2);                // still wrong: asks again
    engine[6] = "LJ1AUD";
    tick(6000);
    assert(asked.size() == 2);

    tables.OnRequested(6, "LJ2AUD", 7000);    // next mission replaces the table for that slot
    tick(8100);
    assert(asked.size() == 3 && asked[2] == "LJ2AUD");

    tables.Reset();
    tick(20000);
    assert(asked.size() == 3);
    return 0;
}
