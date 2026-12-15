#include "../src/shared/playtest_drive_policy.hpp"
#include <cassert>

int main() {
    using P = gciv::policy::PlaytestDrivePolicy;
    uint32_t absent = 0;
    // Grace period: never ends, even when not seated.
    assert(!P::LeftCar(1000, 1400, false, &absent) && absent == 0);
    assert(!P::LeftCar(1000, 3999, false, &absent));
    // After the grace: must stay out for kAbsentMs.
    assert(!P::LeftCar(1000, 4000, false, &absent) && absent == 4000);
    assert(!P::LeftCar(1000, 5499, false, &absent));
    assert(P::LeftCar(1000, 5500, false, &absent));
    // A flicker resets the timer.
    absent = 0;
    assert(!P::LeftCar(1000, 4000, false, &absent));
    assert(!P::LeftCar(1000, 4500, true, &absent) && absent == 0);
    assert(!P::LeftCar(1000, 5900, false, &absent));
    return 0;
}
