#include "../src/shared/gone_peds_policy.hpp"
#include <cassert>

int main() {
    using G = gciv::policy::GonePeds;
    const std::vector<uint32_t> ids{11319, 1, 0xFFFFFFFFu, 0xFFFFFFFEu, 0xFFFFFFFDu, 0xFFFFFFFCu};
    assert(G::Decode(G::Encode(ids).c_str()) == ids && ("@SYS:" + G::Encode(ids)).size() <= 63);
    assert(!G::Remove(0, 9000) && !G::Remove(1000, 1100) && G::Remove(1000, 1300));
    assert(G::Decode("PGN:").empty() && G::Decode("PRT:1").empty() && G::Decode("PGN:0,x").empty());
    assert((G::Decode("PGN:2C37,zz,5") == std::vector<uint32_t>{0x2C37}));
}
