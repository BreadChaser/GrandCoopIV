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

    void Reset() { slots_.clear(); lastCheckMs_ = 0; }

    void OnRequested(uint32_t slot, const std::string& name, uint32_t nowMs) { slots_[slot] = {name, nowMs}; }

    // isLoaded(slot, name) asks the engine, request(slot, name) loads the table.
    template <typename IsLoaded, typename Request>
    void Tick(uint32_t nowMs, IsLoaded isLoaded, Request request) {
        if (lastCheckMs_ != 0 && TimeDiffMs(nowMs, lastCheckMs_) < static_cast<int32_t>(kCheckMs)) return;
        lastCheckMs_ = nowMs ? nowMs : 1u;
        for (auto& [slot, table] : slots_) {
            if (TimeDiffMs(nowMs, table.requestedMs) < static_cast<int32_t>(kRetryMs) || isLoaded(slot, table.name)) continue;
            table.requestedMs = nowMs;
            request(slot, table.name);
        }
    }

private:
    struct Table { std::string name; uint32_t requestedMs = 0; };
    std::map<uint32_t, Table> slots_;
    uint32_t lastCheckMs_ = 0;
};

} // namespace gciv::policy
