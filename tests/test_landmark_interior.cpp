#include "../src/shared/landmark_interior.hpp"
#include <initializer_list>
#include <cassert>

int main() {
    using gciv::policy::RestoreLandmarkInterior;
    constexpr uint32_t apartment = 0xB073342Cu;
    uint32_t cached = 0, available = 0;
    int probes = 0, activations = 0;
    auto lookup = [&](float x, float y, float z, uint32_t* handle) {
        ++probes;
        if (x == 891.f && y == -499.f && z == 19.4f) *handle = available;
    };
    auto activate = [&](uint32_t handle, bool enabled) {
        assert(enabled && handle && handle == available);
        ++activations;
    };
    // The exterior is already intact. No building replacement is needed to retry.
    RestoreLandmarkInterior(apartment, cached, lookup, activate);
    assert(probes == 1 && activations == 0);
    available = 9997;
    RestoreLandmarkInterior(apartment, cached, lookup, activate);
    RestoreLandmarkInterior(apartment, cached, lookup, activate);
    assert(activations == 1 && cached == available);
    available = 0;
    RestoreLandmarkInterior(apartment, cached, lookup, activate);
    available = 9997;
    RestoreLandmarkInterior(apartment, cached, lookup, activate);
    assert(activations == 2);
    available = 1234;
    RestoreLandmarkInterior(apartment, cached, lookup, activate);
    assert(activations == 3);
    for (uint32_t model : {0x0ABF4FAFu, 0x22CFD47Au, 0x3171F30Au, 0u, 42u})
        RestoreLandmarkInterior(model, cached, lookup, activate);
    assert(probes == 6 && activations == 3);
    cached = 0;
    RestoreLandmarkInterior(0x508968BBu, cached,
        [&](float x, float y, float z, uint32_t* handle) {
            assert(x == 815.5f && y == -256.f && z == 15.5f);
            *handle = available;
        }, activate);
    assert(activations == 4);
}
