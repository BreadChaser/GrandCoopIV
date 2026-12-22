#include "../src/shared/vehicle_extras_policy.hpp"
#include <cassert>

int main() {
    using V = gciv::policy::VehicleExtras;
    const std::vector<V> cars{{1489, 0x24, -1}, {0xFFFFFFFFu, 0x3FE, 3}, {0xFFFFFFFEu, 0, 31}};
    const std::string text = V::Encode(cars);
    assert(("@SYS:" + text).size() < 63); // fits the longest message
    const auto back = V::Decode(text.c_str());
    assert(back.size() == 3 && back[0].Same(cars[0]) && back[1].Same(cars[1]) && back[2].Same(cars[2]));
    assert(V::Decode("VDO:1:2").empty() && V::Decode("VXT:").empty() && V::Decode("VXT:x,,0.1.1,5.2.99").empty());
    assert(V::Decode("VXT:5.FFFF.-1")[0].parts == 0x3FE);
}
