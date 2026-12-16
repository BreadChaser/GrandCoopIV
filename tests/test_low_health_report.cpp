#include "../src/shared/low_health_report_policy.hpp"
#include <cassert>

int main() {
    using P = gciv::policy::LowHealthReportPolicy;
    P::State s;
    assert(!P::ShouldReport(s, 200, 1000));
    assert(P::ShouldReport(s, 133, 1000));            // first low value
    assert(!P::ShouldReport(s, 133, 9000));           // regression: same value is not repeated
    assert(!P::ShouldReport(s, 133, 60000));
    assert(!P::ShouldReport(s, 120, 2000 + 1000));    // a drop within 4 s waits
    assert(P::ShouldReport(s, 120, 61000));           // a drop is reported
    assert(!P::ShouldReport(s, 125, 70000));          // armour/health pickup partial rise: quiet
    assert(!P::ShouldReport(s, 180, 71000));          // recovered: re-armed
    assert(P::ShouldReport(s, 130, 71500));
    P::State z;
    assert(P::ShouldReport(z, 101, 0));               // tick 0 still records a report
    assert(!P::ShouldReport(z, 101, 100));
    return 0;
}
