#include "../src/shared/anim_audit_policy.hpp"
#include "../src/shared/car_entry_policy.hpp"
#include <cassert>

using namespace gciv;
using namespace gciv::policy;

int main() {
    using C = CarEntryPolicy;
    // Sender
    C::Tracker t;
    assert(C::Flags(t, false, false, false, 0) == 0);
    assert(C::Flags(t, false, false, true, 1234) == PF_ENTERING_CAR);
    assert(C::Flags(t, false, false, true, 0) == 0);           // target not synced: nothing to announce
    assert(C::Flags(t, true, false, true, 1234) == 0);         // still sitting down
    assert(C::Flags(t, true, false, false, 1234) == 0);        // never seated yet (bike, odd vehicle)
    assert(C::Flags(t, true, true, false, 1234) == 0);         // seated
    assert(C::Flags(t, true, false, false, 1234) == PF_EXITING_CAR);
    assert(C::Flags(t, false, false, false, 0) == 0);          // out: tracker resets
    assert(C::Flags(t, true, false, false, 1234) == 0);
    // Receiver
    assert(!C::WantsCar(0));
    assert(C::WantsCar(PF_IN_VEHICLE));
    assert(C::WantsCar(PF_ENTERING_CAR));
    assert(!C::WantsCar(PF_IN_VEHICLE | PF_EXITING_CAR));       // copy starts getting out now
    assert(C::WantsCar(PF_IN_VEHICLE | PF_DEAD | PF_EXITING_CAR)); // dead stays seated
    assert(!C::WantsCar(PF_ENTERING_CAR | PF_DEAD));
    assert(!C::WantsCar(PF_ENTERING_CAR | PF_IN_CUTSCENE));
    assert(C::EntryOnly(PF_ENTERING_CAR));
    assert(!C::EntryOnly(PF_ENTERING_CAR | PF_IN_VEHICLE));
    assert(C::WaitingForVehicle(PF_IN_VEHICLE, 350));
    assert(!C::WaitingForVehicle(PF_IN_VEHICLE, 0));
    assert(!C::WaitingForVehicle(PF_IN_VEHICLE | PF_EXITING_CAR, 350));
    assert(!C::WaitingForVehicle(PF_ENTERING_CAR, 350));
    // The new bits stay clear of every bit protocol.hpp defines.
    assert((PF_ENTERING_CAR & (PF_RELOADING * 2 - 1)) == 0 && (PF_EXITING_CAR & (PF_RELOADING * 2 - 1)) == 0);

    // Audit ignores the car channel while getting in or out.
    using A = AnimAuditPolicy;
    const uint8_t want = A::Wanted(PF_IN_VEHICLE | PF_EXITING_CAR, 0.0f);
    A::Observed out{false, false, false, false, false, false, 0.0f};
    assert((A::Settle(PF_IN_VEHICLE | PF_EXITING_CAR, want, A::Got(out)) & (1u << A::InCar)) != 0);
    assert((A::Settle(PF_IN_VEHICLE, want, A::Got(out)) & (1u << A::InCar)) == 0);
    return 0;
}
