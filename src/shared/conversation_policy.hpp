#pragma once

#include <cstddef>
#include <cstdint>

namespace gciv {
namespace policy {

class ConversationSource {
public:
    enum class Route { Drop, Hold, Apply };

    bool Update(uint32_t hostId, uint32_t localId, uint32_t roleSequence) {
        if (localId == 0u) return false;
        if (localId_ != 0u && static_cast<int32_t>(roleSequence - roleSequence_) <= 0) return false;
        hostId_ = hostId;
        localId_ = localId;
        roleSequence_ = roleSequence;
        return true;
    }

    Route Classify(uint32_t senderId, uint32_t sequence) const {
        if (senderId == 0u || senderId == localId_) return Route::Drop;
        if (localId_ == 0u) return Route::Hold;
        if (static_cast<int32_t>(sequence - roleSequence_) <= 0) return Route::Drop;
        return senderId == hostId_ ? Route::Apply : Route::Hold;
    }

private:
    uint32_t hostId_ = 0;
    uint32_t localId_ = 0;
    uint32_t roleSequence_ = 0;
};

// Remember the native conversation we created. If the game replaces it or
// starts it again, releasing the network playback must leave local speech alone.
class ConversationPlaybackOwner {
public:
    void Record(uint32_t id, uint64_t signature, int16_t line) {
        id_ = signature != 0u ? id : 0u;
        signature_ = signature;
        lastLine_ = line;
    }

    bool Observe(uint64_t signature, int16_t line) {
        if (id_ == 0u) return false;
        if (signature != signature_ || line < lastLine_) {
            *this = {};
            return false;
        }
        lastLine_ = line;
        return true;
    }

    uint32_t Id() const { return id_; }
    int16_t LastLine() const { return lastLine_; }

private:
    uint32_t id_ = 0;
    uint64_t signature_ = 0;
    int16_t lastLine_ = -1;
};

// Pure portable order-independent reassembly & gating policy for GTA IV
// scripted conversations and mobile phone calls (CNV2 protocol).
struct ConversationAssembly {
    static constexpr uint32_t kMaxSpeakers      = 9u;
    static constexpr uint32_t kMaxLines         = 50u;
    static constexpr uint8_t  kSplitSubKeyFlag  = 0x80u;
    static constexpr uint32_t kGxtWaitMaxMs     = 1200u;
    static constexpr uint32_t kStaleAssemblyMs  = 5000u;
    static constexpr uint32_t kResumeCueMaxMs   = 1200u;
    static constexpr uint32_t kClearPrintsGuard = 1000u;

    struct Line {
        uint8_t spk      = 0;
        int8_t  listener = 9;
        uint8_t flag     = 0;
        char    audioRef[64]{};
        char    subKey[32]{};
    };

    uint32_t convId           = 0;
    uint32_t receivedMs       = 0;
    bool     hasHeader        = false;
    bool     isPhone          = false;
    bool     displaySub       = true;
    bool     addToBrief       = false;
    uint8_t  expectedSpeakers = 0;
    uint8_t  expectedLines    = 0;
    bool     started          = false;
    bool     hostPaced        = false;
    uint8_t  cuedLine         = 0;
    uint8_t  firstPlayedLine  = 0;
    uint8_t  nextUnplayedLine = 0;

    char     speakers[kMaxSpeakers][64]{};
    bool     speakerSeen[kMaxSpeakers]{};

    Line     lines[kMaxLines]{};
    bool     lineSeen[kMaxLines]{};
    bool     needSubKey[kMaxLines]{};

    static int32_t WrapDiffMs(uint32_t a, uint32_t b) {
        return static_cast<int32_t>(a - b);
    }

    static void CopyStr(char* dst, size_t dstSize, const char* src) {
        if (!dst || dstSize == 0) return;
        if (!src) { dst[0] = '\0'; return; }
        size_t i = 0;
        for (; i + 1 < dstSize && src[i] != '\0'; ++i) dst[i] = src[i];
        dst[i] = '\0';
    }

    void Reset() {
        convId = 0;
        receivedMs = 0;
        hasHeader = false;
        isPhone = false;
        displaySub = true;
        addToBrief = false;
        expectedSpeakers = 0;
        expectedLines = 0;
        started = false;
        hostPaced = false;
        cuedLine = 0;
        firstPlayedLine = 0;
        nextUnplayedLine = 0;
        for (uint32_t s = 0; s < kMaxSpeakers; ++s) {
            speakers[s][0] = '\0';
            speakerSeen[s] = false;
        }
        for (uint32_t i = 0; i < kMaxLines; ++i) {
            lines[i] = Line{};
            lineSeen[i] = false;
            needSubKey[i] = false;
        }
    }

    bool AcceptConvId(uint32_t id, uint32_t nowMs) {
        if (id == 0u) return false;
        if (convId != 0u && static_cast<int32_t>(id - convId) < 0) return false;
        if (id != convId) {
            Reset();
            convId = id;
            receivedMs = nowMs;
        }
        return !started;
    }

    bool OnHeader(uint32_t id, bool phone, bool sub, bool brief,
                  uint32_t numSpk, uint32_t numLines, uint32_t nowMs, bool paced = false) {
        if (numSpk > kMaxSpeakers || numLines == 0u || numLines > kMaxLines) return false;
        if (!AcceptConvId(id, nowMs)) return false;
        hasHeader        = true;
        isPhone          = phone;
        displaySub       = sub;
        addToBrief       = brief;
        expectedSpeakers = static_cast<uint8_t>(numSpk);
        expectedLines    = static_cast<uint8_t>(numLines);
        hostPaced        = paced && !phone && numLines > 1u;
        if (cuedLine >= expectedLines) cuedLine = 0;
        return true;
    }

    bool OnSpeaker(uint32_t id, uint32_t spkIdx, const char* voice, uint32_t nowMs) {
        if (spkIdx >= kMaxSpeakers || !voice || voice[0] == '\0') return false;
        if (!AcceptConvId(id, nowMs)) return false;
        CopyStr(speakers[spkIdx], sizeof(speakers[spkIdx]), voice);
        speakerSeen[spkIdx] = true;
        return true;
    }

    bool OnLine(uint32_t id, uint32_t lineIdx, uint32_t spkIdx, int32_t listenerIdx,
                uint32_t rawFlag, const char* audioRef, const char* subKeyOpt, uint32_t nowMs) {
        if (lineIdx >= kMaxLines || spkIdx >= kMaxSpeakers || !audioRef || audioRef[0] == '\0') return false;
        if (listenerIdx < 0 || listenerIdx > 9) listenerIdx = 9;
        if (!AcceptConvId(id, nowMs)) return false;
        Line& ln    = lines[lineIdx];
        ln.spk      = static_cast<uint8_t>(spkIdx);
        ln.listener = static_cast<int8_t>(listenerIdx);
        ln.flag     = static_cast<uint8_t>(rawFlag & 0x7Fu);
        CopyStr(ln.audioRef, sizeof(ln.audioRef), audioRef);
        const bool expectsSplitSub = ((rawFlag & kSplitSubKeyFlag) != 0u);
        if (subKeyOpt && subKeyOpt[0] != '\0') {
            CopyStr(ln.subKey, sizeof(ln.subKey), subKeyOpt);
            needSubKey[lineIdx] = false;
        } else if (expectsSplitSub) {
            needSubKey[lineIdx] = (ln.subKey[0] == '\0');
        } else {
            CopyStr(ln.subKey, sizeof(ln.subKey), audioRef);
            needSubKey[lineIdx] = false;
        }
        lineSeen[lineIdx] = true;
        return true;
    }

    bool OnSubKey(uint32_t id, uint32_t lineIdx, const char* subKey, uint32_t nowMs) {
        if (lineIdx >= kMaxLines || !subKey || subKey[0] == '\0') return false;
        if (!AcceptConvId(id, nowMs)) return false;
        CopyStr(lines[lineIdx].subKey, sizeof(lines[lineIdx].subKey), subKey);
        needSubKey[lineIdx] = false;
        return true;
    }

    bool OnCue(uint32_t id, uint32_t index, uint32_t nowMs) {
        if (index >= kMaxLines || (id != convId && !AcceptConvId(id, nowMs))) return false;
        if (id == 0u || (hasHeader && (!hostPaced || index >= expectedLines)) || index <= cuedLine) return false;
        cuedLine = static_cast<uint8_t>(index);
        receivedMs = nowMs;
        return true;
    }

    uint32_t FirstPlaybackLine() const { return hostPaced ? cuedLine : 0u; }

    void PrepareResume() {
        started = false;
    }

    void MarkPlaybackStarted(uint32_t firstLine) {
        firstPlayedLine = static_cast<uint8_t>(firstLine);
        started = true;
        ObservePlaybackLine(0);
    }

    void ObservePlaybackLine(int16_t localLine) {
        if (!hostPaced || localLine < 0) return;
        const uint32_t index = firstPlayedLine + static_cast<uint32_t>(localLine);
        if (index >= nextUnplayedLine && index < expectedLines) {
            nextUnplayedLine = static_cast<uint8_t>(index + 1u);
        }
    }

    bool HasResumeCue(uint32_t nowMs) const {
        if (!started || !hostPaced || cuedLine < nextUnplayedLine || cuedLine >= expectedLines) return false;
        const int32_t age = WrapDiffMs(nowMs, receivedMs);
        return age >= 0 && age < static_cast<int32_t>(kResumeCueMaxMs);
    }

    bool HoldNextLine(int16_t localLine) const {
        if (!hostPaced || !started || localLine < 0) return false;
        const uint32_t playing = firstPlayedLine + static_cast<uint32_t>(localLine);
        return playing >= cuedLine && playing + 1u < expectedLines;
    }

    bool IsComplete() const {
        if (convId == 0u || started || !hasHeader || expectedLines == 0u) return false;
        uint32_t spkCount = 0u;
        for (uint32_t s = 0; s < kMaxSpeakers; ++s) {
            if (speakerSeen[s]) ++spkCount;
        }
        if (spkCount < expectedSpeakers) return false;
        for (uint32_t i = 0; i < expectedLines; ++i) {
            if (!lineSeen[i] || needSubKey[i]) return false;
        }
        return true;
    }

    bool IsStale(uint32_t nowMs) const {
        if (convId == 0u || started) return false;
        int32_t dt = WrapDiffMs(nowMs, receivedMs);
        return dt >= static_cast<int32_t>(kStaleAssemblyMs);
    }

    static uint32_t FirstLineToRelay(int16_t currentLine, uint32_t totalLines) {
        if (currentLine < 0) return 0u;
        const uint32_t index = static_cast<uint32_t>(currentLine);
        return index < totalLines ? index : totalLines;
    }

    static bool ShouldAbortHostEarly(int16_t maxObservedLine, uint32_t totalLines) {
        if (totalLines == 0u) return false;
        return maxObservedLine >= 0 && static_cast<uint32_t>(maxObservedLine + 1) < totalLines;
    }

    static bool ShouldSuppressClearPrints(bool convActiveNow, uint32_t lastConvStartMs, uint32_t nowMs) {
        if (convActiveNow) return true;
        if (lastConvStartMs == 0u) return false;
        int32_t dt = WrapDiffMs(nowMs, lastConvStartMs);
        return dt >= 0 && dt < static_cast<int32_t>(kClearPrintsGuard);
    }
};

// Only one scripted conversation can play at a time. An abort supersedes
// earlier IDs too, even when their own aborts are still in transit.
class ConversationAbortBoundary {
public:
    bool Allows(uint32_t id) const {
        return id != 0u && (through_ == 0u || static_cast<int32_t>(id - through_) > 0);
    }

    // Return whether the client needs to recheck ownership and stop native speech.
    bool OnAbort(uint32_t id, ConversationAssembly& pending, uint32_t ownedId) {
        if (!Allows(id)) return false;
        through_ = id;
        if (pending.convId != 0u && !Allows(pending.convId)) pending.Reset();
        return ownedId != 0u && !Allows(ownedId);
    }

private:
    uint32_t through_ = 0;
};

} // namespace policy
} // namespace gciv
