#pragma once

#include "net_client.hpp"
#include "../shared/bowling_policy.hpp"

namespace gciv {

// The bowling script scores against the host's physics. Relay the results it
// draws on the lane's TV via the existing co-op toast channel.
class BowlingScoreSync {
public:
    void Capture(const char* key, float x, float y, int number) {
        frame_.Observe(key, x, y, number);
    }

    void Reset() {
        frame_ = {};
        published_ = {};
        lastBoardMs_ = 0;
    }

    bool Active(uint32_t nowMs) const {
        return lastBoardMs_ != 0 && nowMs - lastBoardMs_ < 1000u;
    }

    void TickHost(uint32_t nowMs, NetClient& net) {
        if (frame_.rows[0].total >= 0) {
            lastBoardMs_ = nowMs;
            for (size_t i = 0; i < frame_.rows.size(); ++i) {
                const auto& row = frame_.rows[i];
                const auto& previous = published_.rows[i];
                if (row.total < 0 || row == previous) continue;
                char latest = 0;
                for (size_t j = 0; j < row.rolls.size(); ++j) {
                    if (row.rolls[j] != 0 && row.rolls[j] != previous.rolls[j]) {
                        latest = row.rolls[j];
                    }
                }
                if (latest == 0 && (previous.total < 0 || previous.total == row.total)) continue;
                CoopCmdPayload cmd{};
                cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
                const char* label = i == 0 ? "Niko" : "Opponent";
                if (latest != 0) {
                    std::snprintf(cmd.text, sizeof(cmd.text), "Bowling  %s  %c  |  Total %d",
                                  label, latest, row.total);
                } else {
                    std::snprintf(cmd.text, sizeof(cmd.text), "Bowling  %s  |  Total %d", label, row.total);
                }
                net.SendReliable(MsgType::CoopCmd, cmd);
            }
            published_ = frame_;
        } else if (!Active(nowMs)) {
            published_ = {};
        }
        frame_ = {};
    }

private:
    policy::BowlingScore frame_{};
    policy::BowlingScore published_{};
    uint32_t lastBoardMs_ = 0;
};

} // namespace gciv
