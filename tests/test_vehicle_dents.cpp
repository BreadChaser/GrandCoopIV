#include "../src/shared/vehicle_dents_policy.hpp"
#include <cassert>

int main() {
    using D = gciv::policy::VehicleDents;
    assert(D::Level(0) == 0 && D::Level(0.047f) == 1 && D::Level(0.302f) == 6 && D::Level(2) == 9 && D::Level(NAN) == 0);
    assert(D::Missing(0, 0) == 0 && D::Missing(1, 0) == 50 && D::Missing(6, 2) == 200 && D::Missing(3, 2) == 0 && D::Missing(2, 7) == 0);
    const D::Levels levels{6, 0, 1, 9, 0, 0, 0, 3, 0, 2};
    uint32_t net = 0;
    D::Levels back{};
    assert(D::Encode(0x5DE, levels) == "VDT:5DE:6019000302" && D::Decode("VDT:5DE:6019000302", net, back) && net == 0x5DE && back == levels);
    assert(!D::Decode("VDT:0:6019000302", net, back) && !D::Decode("VDT:5:60190", net, back) && !D::Decode("VDO:5:1", net, back));
}
