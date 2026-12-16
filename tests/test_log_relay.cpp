#include "../src/shared/log_relay_policy.hpp"

#include <cstdio>
#include <string>

using gciv::policy::LogRelayPolicy;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

int main() {
    CHECK(LogRelayPolicy::ShouldRelay("RemoteProtagonist: fallback (neutral pad unavailable)"));
    CHECK(LogRelayPolicy::ShouldRelay("Loader update: ASI current"));
    CHECK(LogRelayPolicy::ShouldRelay("Mission camera: host view not shown (paused)"));
    CHECK(!LogRelayPolicy::ShouldRelay("WorldSync: Spawned remote ped"));
    CHECK(!LogRelayPolicy::ShouldRelay(nullptr));

    CHECK(LogRelayPolicy::Chunks("").empty());
    auto one = LogRelayPolicy::Chunks("short line");
    CHECK(one.size() == 1 && one[0] == "short line");

    std::string longLine(100, 'x');
    auto parts = LogRelayPolicy::Chunks(longLine);
    CHECK(parts.size() == 3);
    CHECK(parts[0].rfind("1/3 ", 0) == 0);
    for (const auto& p : parts) CHECK(p.size() <= LogRelayPolicy::kChunkChars + 4);

    auto capped = LogRelayPolicy::Chunks(std::string(1000, 'y'));
    CHECK(capped.size() == LogRelayPolicy::kMaxChunksPerLine);

    if (failures == 0) std::printf("test_log_relay: ALL PASS\n");
    return failures == 0 ? 0 : 1;
}
