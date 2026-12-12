#include "../src/shared/wanted_policy.hpp"
#include <cassert>

int main() {
    using Policy = gciv::policy::WantedPolicy;
    using A = Policy::Action;
    Policy p;
    assert(p.Observe(500, 1, 3, false) == A::Match);
    assert(p.Observe(1000, 1, 1, false) == A::Ignore);
    assert(p.Observe(1500, 1, 3, false) == A::RequestRise);
    assert(p.Observe(1500, 1, 3, false) == A::Ignore);
    assert(p.Observe(1000, 0, 3, false) == A::Ignore);
    assert(p.Observe(2000, 3, 3, false) == A::Ignore);
    assert(p.Observe(2500, 1, 3, false) == A::Match);
    assert(p.Observe(3000, 0, 1, false) == A::Clear);
    assert(p.Observe(3500, 0, 0, false) == A::Ignore);
    assert(p.Observe(4000, 0, 2, false) == A::RequestRise);
    assert(p.Observe(4500, 0, 2, false) == A::Clear);
    assert(p.Observe(5000, 0, 3, true) == A::Clear);
    assert(p.Observe(5500, 2, 0, true) == A::Ignore);
    assert(p.Observe(6000, 2, 0, false) == A::Match);
    assert(p.Observe(6500, 7, 0, false) == A::Ignore);
    assert(Policy::AcceptRise(1550, 1500, 1, 1, 3));
    assert(!Policy::AcceptRise(1550, 1500, 0, 1, 3));
    assert(!Policy::AcceptRise(1550, 1500, 1, 1, 7));
    assert(!Policy::AcceptRise(3100, 1500, 1, 1, 3));
    assert(!Policy::AcceptRise(1400, 1500, 1, 1, 3));
    assert(Policy::AcceptRise(5, UINT32_MAX - 50, 0, 0, 2));
}
