#include "../src/shared/swap_footing_policy.hpp"
#include <cassert>

int main() {
    using P = gciv::policy::SwapFootingPolicy;
    assert(P::Watch(1000, 5000, 10) && !P::Watch(1000, 12000, 10) && !P::Watch(1000, 5000, 100));
    assert(P::Buried(12.0f, 12.0f));                                // up to the waist
    assert(!P::Buried(12.0f, 11.0f) && !P::Buried(12.0f, 11.2f));   // stands on it, one foot on a kerb
    assert(!P::Buried(12.0f, 12.8f));                               // an awning
    assert(!P::Buried(12.0f, 5.0f) && !P::Buried(12.0f, 14.5f));    // in the air; a storey above
}
