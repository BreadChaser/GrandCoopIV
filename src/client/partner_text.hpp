#pragma once

#include "iv_natives.hpp"
#include "../shared/late_text_policy.hpp"

#include <cstdio>
#include <cstring>

namespace gciv {

// Partner: the Host's objective and tip texts. What comes while he still watches a scene is shown after it.
class PartnerText {
public:
    // True: cmd was one of these texts.
    bool Apply(const char* cmd, bool inScene, uint32_t nowMs) {
        unsigned dur = 0;
        char key[48] = {};
        if (std::strncmp(cmd, "PRT:", 4) == 0 || std::strncmp(cmd, "PRQ:", 4) == 0) {
            if (std::sscanf(cmd + 4, "%u:%47s", &dur, key) != 2 || key[0] == '\0') return true;
            if (dur < 500u || dur > 30000u) dur = 5000u;
            queued_ = cmd[2] == 'Q'; // waits for the text on screen instead of replacing it
            if (!objective_.Keep(inScene, key, dur, nowMs)) Show(key, dur);
            return true;
        }
        if (std::strncmp(cmd, "HLP:", 4) == 0) {
            if (cmd[4] != '\0' && !tip_.Keep(inScene, cmd + 4, 0, nowMs)) iv::PrintHelp(cmd + 4);
            return true;
        }
        return false;
    }

    void OnClearPrints() { objective_.Clear(); }

    void Tick(bool inScene, uint32_t nowMs) {
        std::string key;
        uint32_t dur = 0;
        if (objective_.Take(inScene, nowMs, key, dur)) {
            GCIV_LOG("ScriptEnvSync: objective '%s' shown after the scene", key.c_str());
            Show(key.c_str(), dur);
        }
        if (tip_.Take(inScene, nowMs, key, dur)) {
            GCIV_LOG("ScriptEnvSync: tip '%s' shown after the scene", key.c_str());
            iv::PrintHelp(key.c_str());
        }
    }

    void Reset() {
        objective_.Clear();
        tip_.Clear();
    }

private:
    void Show(const char* key, uint32_t dur) const {
        if (queued_) iv::Print(key, dur, true);
        else iv::PrintNow(key, dur, true);
    }

    bool queued_ = false;
    policy::LateText objective_, tip_;
};

} // namespace gciv
