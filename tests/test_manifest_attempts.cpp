#include "../src/shared/manifest_attempts.hpp"
#include <cassert>

int main() {
    gciv::ManifestAttempts m;
    for (uint32_t i = 0; i < 10; ++i) {
        const auto now = i * 300u;
        assert(m.Due(now) && !m.Exhausted());
        m.Record(now, 10051);
        assert(!m.Due(now + 299));
    }
    assert(m.Due(3000) && m.Exhausted() && !m.sent && m.lastError == 10051);
    m = {};
    assert(m.Due(0) && !m.Exhausted() && m.lastError == 0);
    m.Record(UINT32_MAX - 99, 10035);
    assert(!m.Due(199) && m.Due(200));
    m.Record(200, 0);
    assert(m.sent == 1 && m.attempts == 2 && m.lastError == 10035);
}
