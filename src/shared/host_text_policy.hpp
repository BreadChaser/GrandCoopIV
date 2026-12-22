#pragma once

#include "sync_policies.hpp"

#include <cstdint>
#include <map>
#include <string>

namespace gciv::policy {

// The Host's loaded text tables (slot -> name, e.g. 6 -> LJ1AUD), kept loaded on the Partner. His own
// story scripts load their tables into the same slots, and then every relayed line plays without its
// subtitle, so a table that went missing is asked for again.
class HostTextTables {
public:
    static constexpr uint32_t kCheckMs = 250;   // how often the slots are looked at
    static constexpr uint32_t kRetryMs = 1000;  // a request needs time to stream in
    static constexpr uint32_t kSlowRetryMs = 8000; // after kFastTries in a row without success
    static constexpr int      kFastTries = 3;

    void Reset() { slots_.clear(); lastCheckMs_ = 0; }

    void OnRequested(uint32_t slot, const std::string& name, uint32_t nowMs) { slots_[slot] = {name, nowMs, 0}; }

    // isLoaded(slot, name) asks the engine, request(slot, name, first) loads the table. Only the first
    // try after a loss is worth holding dialogue back for: a table that never loads must not mute it.
    template <typename IsLoaded, typename Request>
    void Tick(uint32_t nowMs, IsLoaded isLoaded, Request request) {
        if (lastCheckMs_ != 0 && TimeDiffMs(nowMs, lastCheckMs_) < static_cast<int32_t>(kCheckMs)) return;
        lastCheckMs_ = nowMs ? nowMs : 1u;
        for (auto& [slot, table] : slots_) {
            const uint32_t wait = table.tries < kFastTries ? kRetryMs : kSlowRetryMs;
            if (TimeDiffMs(nowMs, table.requestedMs) < static_cast<int32_t>(wait)) continue;
            if (isLoaded(slot, table.name)) {
                table.tries = 0;
                continue;
            }
            table.requestedMs = nowMs;
            request(slot, table.name, table.tries++ == 0);
        }
    }

private:
    struct Table { std::string name; uint32_t requestedMs = 0; int tries = 0; };
    std::map<uint32_t, Table> slots_;
    uint32_t lastCheckMs_ = 0;
};

} // namespace gciv::policy
