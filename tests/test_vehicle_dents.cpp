#include "../src/shared/vehicle_dents_policy.hpp"
#include <cassert>

int main() {
    using D = gciv::policy::VehicleDents;
    assert(D::Level(0) == 0 && D::Level(0.047f) == 1 && D::Level(0.302f) == 6 && D::Level(2) == 9 && D::Level(NAN) == 0);
    assert(D::Missing(0, 0) == 0 && D::Missing(1, 0) == 50 && D::Missing(6, 2) == 200 && D::Missing(3, 2) == 0 && D::Missing(2, 7) == 0);
    const D::Levels levels{6, 0, 1, 9, 0, 0, 0, 3, 0, 2};
    uint32_t net = 0;
    D::Levels back{};
    assert(D::Repaired({}, {0, 0, 2}) && !D::Repaired({}, {0, 1}) && !D::Repaired({1}, {0, 5}));
    int tank = 0;
    assert(D::Encode(0x5DE, levels, -3) == "VDT:5DE:6019000302:-3" && D::Decode("VDT:5DE:6019000302:-3", net, back, tank));
    assert(net == 0x5DE && back == levels && tank == -3);
    assert(D::Decode("VDT:5DE:6019000302", net, back, tank) && tank == D::kTankFull);
    assert(!D::Decode("VDT:0:6019000302:1", net, back, tank) && !D::Decode("VDT:5:60190", net, back, tank) && !D::Decode("VDO:5:1", net, back, tank));
    assert(D::Tank(1000) == 20 && D::Tank(960) == 19 && D::Tank(-1) == -1 && D::Tank(-9999) == -20 && D::Tank(NAN) == 20);
    assert(("@SYS:" + D::Encode(0xFFFFFFFFu, levels, -20)).size() < 63);
}
