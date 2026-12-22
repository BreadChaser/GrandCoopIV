#pragma once

#include "../shared/exe_sites.hpp"
#include "deep_telemetry.hpp"
#include "iv_hooks.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "../shared/protocol.hpp"
#include "../shared/sync_policies.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace gciv {

// Direct memory-backed Host capture + order-independent Partner reassembly for
// ALL GTA IV scripted conversations AND mobile phone calls (including scripts
// like spcellphone.sco & main.sco loaded before native hooks are installed).
//
// All offsets below verified in GTAIV.exe 1.2.0.43 and 1.2.0.59 (ImageBase 0x00400000):
//   g_ScriptedConversation = exeBase + 0x00E84A60 (readable span 0x32C2)
//   +0x0008  uint8_t   m_bActive
//   +0x000A  uint8_t   m_bIsMobilePhone
//   +0x15EC  Line[50]  stride 0x70: +0x00 int32 spk, +0x04 char[64] audioRef,
//                      +0x44 char[32] subKey, +0x64 int32 listener, +0x6C uint8 flag
//   +0x2BD0  int16_t   m_nCurrentLineIdx
//   +0x2BD2  uint8_t   m_bDisplaySubtitles
//   +0x2BD3  uint8_t   m_bAddToBrief
//   +0x2DF0  uint32_t[9] active speaker ped references
//   +0x2E38  char[9][64] activeSpeakerVoice
class ConversationSync {
public:
    static constexpr uintptr_t kConvStructRva   = 0x00E84A60u;
    static constexpr size_t    kConvReadableLen = 0x32C2u;

    void Reset() {
        ResetHostObservation();
        ResetPartnerPlayback();
        source_ = {};
        earlyFragments_.clear();
        partnerPendingGxts_.clear();
    }

    void OnAuthority(const NetClient& net, uint32_t nowMs) {
        if (!source_.Update(net.GetHostPlayerId(), net.GetLocalPlayerId(),
                            net.GetHostSinceSequence())) return;
        ResetHostObservation();
        ResetPartnerPlayback();
        for (auto it = earlyFragments_.begin(); it != earlyFragments_.end();) {
            const auto route = source_.Classify(it->sender, it->sequence);
            if (route == policy::ConversationSource::Route::Hold &&
                nowMs - it->receivedMs < policy::ConversationAssembly::kStaleAssemblyMs) {
                ++it;
                continue;
            }
            const auto fragment = *it;
            it = earlyFragments_.erase(it);
            if (route == policy::ConversationSource::Route::Apply &&
                nowMs - fragment.receivedMs < policy::ConversationAssembly::kStaleAssemblyMs) {
                ApplyFragment(fragment.cmd, fragment.receivedMs);
            }
        }
    }

    void Receive(const CoopCmdPayload& cmd, uint32_t sender, uint32_t sequence,
                 const NetClient& net, uint32_t nowMs) {
        OnAuthority(net, nowMs);
        using Route = policy::ConversationSource::Route;
        switch (source_.Classify(sender, sequence)) {
            case Route::Drop:
                break;
            case Route::Apply:
                ApplyFragment(cmd, nowMs);
                break;
            case Route::Hold:
                // One full CNV2 message is at most 9 speakers, 50 lines,
                // 50 split subtitles, a header and an abort.
                while (!earlyFragments_.empty() &&
                       nowMs - earlyFragments_.front().receivedMs >=
                           policy::ConversationAssembly::kStaleAssemblyMs) {
                    earlyFragments_.pop_front();
                }
                if (earlyFragments_.size() == 128u) earlyFragments_.pop_front();
                earlyFragments_.push_back({cmd, sender, sequence, nowMs});
                break;
        }
    }

    template <typename FlushGxtsFn>
    void PollHost(uint32_t nowMs, NetClient& net, float lx, float ly, float lz,
                  FlushGxtsFn&& flushGxtsFn) {
#ifdef GCIV_PLAYTEST
        TraceNative();
#endif
        if (!net.IsConnected() || ObserveOwnedPlayback()) return;
        uintptr_t exeBase = IVHooks::Instance().GetExeBase();
        if (exeBase == 0) return;

        const uint8_t* base = reinterpret_cast<const uint8_t*>(exeBase + kConvStructRva);
        if (!IsReadableMemory(base, kConvReadableLen)) return;

        const bool active = (base[0x0008u] != 0);
        if (!active) {
            EndHostConversation(net, lx, ly, lz);
            return;
        }

        const bool isPhone    = (base[0x000Au] != 0);
        const bool displaySub = (base[0x2BD2u] != 0);
        const bool addToBrief = (base[0x2BD3u] != 0);
        int16_t curLine = -1;
        std::memcpy(&curLine, base + 0x2BD0u, sizeof(curLine));

        HostLine lines[policy::ConversationAssembly::kMaxLines]{};
        uint32_t numLines = 0;
        bool speakerUsed[policy::ConversationAssembly::kMaxSpeakers]{};

        for (uint32_t i = 0; i < policy::ConversationAssembly::kMaxLines; ++i) {
            const uint8_t* lp = base + 0x15ECu + i * 0x70u;
            int32_t spk = -1;
            std::memcpy(&spk, lp + 0x00u, sizeof(spk));
            if (spk < 0 || spk >= static_cast<int32_t>(policy::ConversationAssembly::kMaxSpeakers)) {
                break;
            }
            HostLine& out = lines[numLines];
            out.spk = static_cast<uint8_t>(spk);
            CopyAscii(out.audioRef, sizeof(out.audioRef), reinterpret_cast<const char*>(lp + 0x04u), 64);
            CopyAscii(out.subKey,   sizeof(out.subKey),   reinterpret_cast<const char*>(lp + 0x44u), 32);
            if (out.audioRef[0] == '\0') break;
            int32_t listener = 9;
            std::memcpy(&listener, lp + 0x64u, sizeof(listener));
            if (listener < 0 || listener > 9) listener = 9;
            out.listener = static_cast<int8_t>(listener);
            out.flag     = lp[0x6Cu] & 0x7Fu;
            speakerUsed[out.spk] = true;
            ++numLines;
        }
        if (numLines == 0) return;

        if (isPhone) {
            speakerUsed[0] = true;
            speakerUsed[1] = true;
        }

        char voices[policy::ConversationAssembly::kMaxSpeakers][64]{};
        uint32_t numSpeakers = 0;
        for (uint32_t s = 0; s < policy::ConversationAssembly::kMaxSpeakers; ++s) {
            if (!speakerUsed[s]) continue;
            CopyAscii(voices[s], sizeof(voices[s]),
                      reinterpret_cast<const char*>(base + 0x2E38u + s * 0x40u), 64);
            if (voices[s][0] != '\0') {
                ++numSpeakers;
            }
        }

        // Compute deterministic 64-bit FNV-1a fingerprint of the full conversation payload
        uint64_t fp = 14695981039346656037ULL;
        FnvByte(fp, isPhone ? 1u : 0u);
        FnvByte(fp, displaySub ? 1u : 0u);
        FnvByte(fp, addToBrief ? 1u : 0u);
        FnvByte(fp, static_cast<uint8_t>(numLines));
        for (uint32_t s = 0; s < policy::ConversationAssembly::kMaxSpeakers; ++s) {
            if (voices[s][0] != '\0') {
                FnvByte(fp, static_cast<uint8_t>(s));
                FnvStr(fp, voices[s]);
            }
        }
        for (uint32_t i = 0; i < numLines; ++i) {
            FnvByte(fp, lines[i].spk);
            FnvByte(fp, static_cast<uint8_t>(lines[i].listener));
            FnvByte(fp, lines[i].flag);
            FnvStr(fp, lines[i].audioRef);
            FnvStr(fp, lines[i].subKey);
        }

        if (hostConvWasActive_ && fp == lastHostConvFp_) {
            if (curLine > maxObservedHostLine_) {
                maxObservedHostLine_ = curLine;
                if (hostPaced_ && curLine >= 0 && static_cast<uint32_t>(curLine) < numLines &&
                    static_cast<uint32_t>(curLine) > hostFirstRelayedLine_) {
                    char cue[24]{};
                    std::snprintf(cue, sizeof(cue), "CNV2:Q:%u",
                                  static_cast<uint32_t>(curLine) - hostFirstRelayedLine_);
                    SendSysCmd(net, cue, lx, ly, lz, 0, lastHostConvId_);
                }
            }
            return;
        }

        // When observation resumes after joining or reconnecting, omit lines the
        // host has already finished. Keep the full fingerprint and native indices
        // above for change detection and early-abort tracking.
        const uint32_t firstLine = policy::ConversationAssembly::FirstLineToRelay(curLine, numLines);
        if (firstLine == numLines) return;
        // Scripts can replace dialogue between polls without an inactive tick.
        // Retire the interrupted queue before the replacement starts arriving.
        EndHostConversation(net, lx, ly, lz);
        const uint32_t relayLines = numLines - firstLine;
        hostFirstRelayedLine_ = firstLine;
        hostPaced_ = !isPhone && relayLines > 1u;

        // Flush active Host GXTs immediately BEFORE sending CNV2 packets so Partner
        // receives GXT:<slot>:<name> (e.g. Rp8AUD) with zero 400ms poll lag!
        flushGxtsFn();

        uint32_t convId = ++hostConvSeq_;
        if (convId == 0u) convId = ++hostConvSeq_;

        // 1. Header packet
        {
            char buf[48];
            std::snprintf(buf, sizeof(buf), "CNV2:H:%u:%u:%u:%u:%u:%u",
                          isPhone ? 1u : 0u, displaySub ? 1u : 0u, addToBrief ? 1u : 0u,
                          numSpeakers, relayLines, hostPaced_ ? 1u : 0u);
            SendSysCmd(net, buf, lx, ly, lz, 0, convId);
        }
        // 2. Speaker packets (strictly 0..8)
        for (uint32_t s = 0; s < policy::ConversationAssembly::kMaxSpeakers; ++s) {
            if (voices[s][0] == '\0') continue;
            char buf[58];
            std::snprintf(buf, sizeof(buf), "CNV2:S:%u:%.46s", s, voices[s]);
            SendSysCmd(net, buf, lx, ly, lz, 0, convId);
        }
        // 3. Line packets (preserving all 5 ADD_LINE_TO_CONVERSATION args, zero truncation)
        for (uint32_t i = 0; i < relayLines; ++i) {
            const HostLine& ln = lines[firstLine + i];
            const bool distinctSub = (ln.subKey[0] != '\0' && std::strcmp(ln.subKey, ln.audioRef) != 0);
            char prefix[24];
            int pLen = std::snprintf(prefix, sizeof(prefix), "CNV2:L:%u:%u:%d:%u:",
                                     i, static_cast<unsigned>(ln.spk),
                                     static_cast<int>(ln.listener),
                                     static_cast<unsigned>(ln.flag));
            const size_t maxBody = 58u;
            const size_t rem = (pLen > 0 && static_cast<size_t>(pLen) < maxBody)
                                   ? (maxBody - static_cast<size_t>(pLen))
                                   : 0u;
            const size_t aLen = std::strlen(ln.audioRef);
            const size_t kLen = std::strlen(ln.subKey);

            if (!distinctSub) {
                char buf[59];
                std::snprintf(buf, sizeof(buf), "%s%.40s", prefix, ln.audioRef);
                SendSysCmd(net, buf, lx, ly, lz, 0, convId);
            } else if (aLen + 1u + kLen <= rem) {
                char buf[59];
                std::snprintf(buf, sizeof(buf), "%s%s|%s", prefix, ln.audioRef, ln.subKey);
                SendSysCmd(net, buf, lx, ly, lz, 0, convId);
            } else {
                // Split into CNV2:L (flag | 0x80) + CNV2:K so neither string is truncated
                char bufL[59];
                std::snprintf(bufL, sizeof(bufL), "CNV2:L:%u:%u:%d:%u:%.38s",
                              i, static_cast<unsigned>(ln.spk),
                              static_cast<int>(ln.listener),
                              static_cast<unsigned>(ln.flag | policy::ConversationAssembly::kSplitSubKeyFlag),
                              ln.audioRef);
                SendSysCmd(net, bufL, lx, ly, lz, 0, convId);
                char bufK[59];
                std::snprintf(bufK, sizeof(bufK), "CNV2:K:%u:%.44s", i, ln.subKey);
                SendSysCmd(net, bufK, lx, ly, lz, 0, convId);
            }
        }

        GCIV_LOG("ConversationSync: Host conv#%u (phone=%d sub=%d spk=%u lines=%u from=%u v0='%s' l0='%s') -> relaying",
                 convId, isPhone ? 1 : 0, displaySub ? 1 : 0, numSpeakers, relayLines,
                 firstLine, voices[0], lines[firstLine].audioRef);
        telem::EmitEvent(net, lx, ly, lz, "SCR_CNV2 %u p=%d s=%u l=%u %s",
                         convId, isPhone ? 1 : 0, numSpeakers, relayLines, lines[firstLine].audioRef);

        hostConvWasActive_   = true;
        lastHostConvFp_      = fp;
        lastHostConvId_      = convId;
        lastHostConvLines_   = numLines;
        maxObservedHostLine_ = curLine;
        (void)nowMs;
    }

    void OnPartnerGxtRequested(uint32_t slot, const char* name, uint32_t nowMs) {
        if (!name || name[0] == '\0' || slot > 16u) return;
        for (auto& g : partnerPendingGxts_) {
            if (g.slot == slot) {
                g.name  = name;
                g.reqMs = nowMs;
                return;
            }
        }
        if (partnerPendingGxts_.size() < 16u) {
            partnerPendingGxts_.push_back(PendingGxt{ slot, std::string(name), nowMs });
        }
    }

    void ApplyFragment(const CoopCmdPayload& cmd, uint32_t nowMs) {
        char text[sizeof(cmd.text) + 1u]{};
        std::memcpy(text, cmd.text, sizeof(cmd.text));
        const char* cmdStr = text + 5; // caller identified the @SYS:CNV2: prefix
        const uint32_t convId = cmd.netId;
        if (std::strcmp(cmdStr, "CNV2:A") == 0) {
            if (aborts_.OnAbort(convId, partnerAsm_, playbackOwner_.Id())) StopOwnedPlayback();
            return;
        }
        if (!aborts_.Allows(convId)) return;
        if (std::strncmp(cmdStr, "CNV2:H:", 7) == 0) {
            unsigned phone = 0, sub = 1, brief = 0, nSpk = 0, nLines = 0, paced = 0;
            if (std::sscanf(cmdStr + 7, "%u:%u:%u:%u:%u:%u",
                            &phone, &sub, &brief, &nSpk, &nLines, &paced) >= 5) {
                partnerAsm_.OnHeader(convId, phone != 0, sub != 0, brief != 0, nSpk, nLines, nowMs, paced == 1);
            }
            return;
        }
        if (std::strncmp(cmdStr, "CNV2:Q:", 7) == 0) {
            unsigned index = 0;
            if (std::sscanf(cmdStr + 7, "%u", &index) == 1) {
                partnerAsm_.OnCue(convId, index, nowMs);
            }
            return;
        }
        if (std::strncmp(cmdStr, "CNV2:S:", 7) == 0) {
            unsigned spk = 0;
            char voice[56]{};
            if (std::sscanf(cmdStr + 7, "%u:%55s", &spk, voice) == 2 && voice[0] != '\0') {
                partnerAsm_.OnSpeaker(convId, spk, voice, nowMs);
            }
            return;
        }
        if (std::strncmp(cmdStr, "CNV2:L:", 7) == 0) {
            unsigned lineIdx = 0, spk = 0, rawFlag = 0;
            int listener = 9;
            char rest[56]{};
            if (std::sscanf(cmdStr + 7, "%u:%u:%d:%u:%55s", &lineIdx, &spk, &listener, &rawFlag, rest) == 5 &&
                rest[0] != '\0') {
                char* sep = std::strchr(rest, '|');
                if (sep) {
                    *sep = '\0';
                    const char* subKey = sep + 1;
                    partnerAsm_.OnLine(convId, lineIdx, spk, listener, rawFlag, rest, subKey, nowMs);
                } else {
                    partnerAsm_.OnLine(convId, lineIdx, spk, listener, rawFlag, rest, nullptr, nowMs);
                }
            }
            return;
        }
        if (std::strncmp(cmdStr, "CNV2:K:", 7) == 0) {
            unsigned lineIdx = 0;
            char subKey[56]{};
            if (std::sscanf(cmdStr + 7, "%u:%55s", &lineIdx, subKey) == 2 && subKey[0] != '\0') {
                partnerAsm_.OnSubKey(convId, lineIdx, subKey, nowMs);
            }
            return;
        }
    }

    void TickPartner(uint32_t nowMs, float lx, float ly, float lz,
                     bool partnerInCutscene, NetClient* net) {
#ifdef GCIV_PLAYTEST
        TraceNative();
#endif
        const bool ownsPlayback = ObserveOwnedPlayback();
        if (ownsPlayback && partnerAsm_.convId == playbackOwner_.Id()) {
            partnerAsm_.ObservePlaybackLine(playbackOwner_.LastLine());
        }
        PaceOwnedPlayback(ownsPlayback);
        // Prune loaded or timed-out pending GXT entries
        for (auto it = partnerPendingGxts_.begin(); it != partnerPendingGxts_.end();) {
            const bool loaded = iv::HasThisAdditionalTextLoaded(it->name.c_str(), it->slot);
            const int32_t age = policy::TimeDiffMs(nowMs, it->reqMs);
            if (loaded || age >= static_cast<int32_t>(policy::ConversationAssembly::kGxtWaitMaxMs)) {
                it = partnerPendingGxts_.erase(it);
            } else {
                ++it;
            }
        }

        if (partnerAsm_.convId == 0u) return;
        if (partnerAsm_.started) {
            if (ownsPlayback || partnerInCutscene || !partnerPendingGxts_.empty() ||
                !partnerAsm_.HasResumeCue(nowMs)) return;
            // The native conversation can end while Host is still speaking. A later
            // cue lets us continue without replaying heard lines or interrupting local speech.
            int16_t localLine = -1;
            if (NativePlaybackSignature(localLine) != 0u) return;
            partnerAsm_.PrepareResume();
        }

        // Drop incomplete or cutscene-blocked assemblies after 5s so they never play stale
        if (partnerAsm_.IsStale(nowMs)) {
            GCIV_LOG("ConversationSync: Dropped stale incomplete conv#%u (hdr=%d lines=%u)",
                     partnerAsm_.convId, partnerAsm_.hasHeader ? 1 : 0,
                     static_cast<unsigned>(partnerAsm_.expectedLines));
            partnerAsm_.Reset();
            return;
        }
        if (partnerInCutscene) return;
        if (!partnerAsm_.IsComplete() || !partnerPendingGxts_.empty()) return;
        const uint32_t firstLine = partnerAsm_.FirstPlaybackLine();
        // Keep the remaining clips queued on recovery so the native player can preload
        // the next clip while the cued one plays. The Host still gates advancement.
        const uint32_t endLine = partnerAsm_.expectedLines;

        // Clear any stuck m_bActive before starting (Start() at 0x009A8B33 fails if m_bActive != 0!)
        iv::AbortScriptedConversation(false);
        iv::NewScriptedConversation();

        uint32_t addedSpk = 0;
        for (uint32_t s = 0; s < policy::ConversationAssembly::kMaxSpeakers; ++s) {
            if (partnerAsm_.speakerSeen[s] && partnerAsm_.speakers[s][0] != '\0') {
                iv::AddNewFrontendConversationSpeaker(s, partnerAsm_.speakers[s]);
                ++addedSpk;
            }
        }
        for (uint32_t i = firstLine; i < endLine; ++i) {
            const auto& ln = partnerAsm_.lines[i];
            const char* sub = (ln.subKey[0] != '\0') ? ln.subKey : ln.audioRef;
            iv::AddLineToConversation(ln.spk, ln.audioRef, sub, ln.listener, ln.flag);
        }

        if (partnerAsm_.isPhone &&
            partnerAsm_.speakers[0][0] != '\0' &&
            partnerAsm_.speakers[1][0] != '\0') {
            iv::StartMobilePhoneCall(0, partnerAsm_.speakers[0], 0, partnerAsm_.speakers[1],
                                     partnerAsm_.displaySub, partnerAsm_.addToBrief);
        } else {
            iv::StartScriptConversation(partnerAsm_.displaySub, partnerAsm_.addToBrief);
        }

        int16_t lineNow = -1;
        const uint64_t signature = NativePlaybackSignature(lineNow);
        const bool activeNow = (signature != 0u);
        playbackOwner_.Record(partnerAsm_.convId, signature, lineNow);

        partnerAsm_.MarkPlaybackStarted(firstLine);
        lastStartedConvMs_  = (nowMs != 0u) ? nowMs : 1u;

        GCIV_LOG("ConversationSync: Partner started conv#%u (phone=%d sub=%d spk=%u lines=%u active=%d l0='%s' from=%u)",
                 partnerAsm_.convId, partnerAsm_.isPhone ? 1 : 0, partnerAsm_.displaySub ? 1 : 0,
                 addedSpk, endLine - firstLine, activeNow ? 1 : 0,
                 partnerAsm_.lines[firstLine].audioRef, firstLine);
        if (net && net->IsConnected()) {
            telem::EmitEvent(*net, lx, ly, lz, "P_CNV2 %u p=%d s=%u l=%u act=%d",
                             partnerAsm_.convId, partnerAsm_.isPhone ? 1 : 0,
                             addedSpk, static_cast<unsigned>(partnerAsm_.expectedLines),
                             activeNow ? 1 : 0);
        }
    }

    bool ShouldSuppressClearPrints(uint32_t nowMs) const {
        const bool activeNow = (iv::GetCurrentScriptedConversationLine() >= 0);
        return policy::ConversationAssembly::ShouldSuppressClearPrints(
            activeNow, lastStartedConvMs_, nowMs);
    }

private:
    struct EarlyFragment {
        CoopCmdPayload cmd;
        uint32_t sender;
        uint32_t sequence;
        uint32_t receivedMs;
    };

    struct HostLine {
        uint8_t spk      = 0;
        int8_t  listener = 9;
        uint8_t flag     = 0;
        char    audioRef[64]{};
        char    subKey[32]{};
    };

    struct PendingGxt {
        uint32_t    slot  = 0;
        std::string name;
        uint32_t    reqMs = 0;
    };

    void EndHostConversation(NetClient& net, float x, float y, float z) {
        if (!hostConvWasActive_) return;
        if (policy::ConversationAssembly::ShouldAbortHostEarly(
                maxObservedHostLine_, lastHostConvLines_)) {
            SendSysCmd(net, "CNV2:A", x, y, z, 0, lastHostConvId_);
            GCIV_LOG("ConversationSync: Host conv#%u aborted early at line %d/%u -> relaying abort",
                     lastHostConvId_, static_cast<int>(maxObservedHostLine_), lastHostConvLines_);
        }
        ResetHostObservation();
    }

    void ResetHostObservation() {
        hostConvWasActive_   = false;
        lastHostConvFp_      = 0;
        lastHostConvId_      = 0;
        lastHostConvLines_   = 0;
        maxObservedHostLine_ = -1;
    }

    void ResetPartnerPlayback() {
        StopOwnedPlayback();
        nativeHoldDeadline_ = 0;
        nativeOriginalDeadline_ = 0;
        partnerAsm_.Reset();
        aborts_ = {};
        lastStartedConvMs_ = 0;
    }

    bool ObserveOwnedPlayback() {
        if (playbackOwner_.Id() == 0u) return false;
        int16_t line = -1;
        const uint64_t signature = NativePlaybackSignature(line);
        return playbackOwner_.Observe(signature, line);
    }

    void StopOwnedPlayback() {
        const uint32_t id = playbackOwner_.Id();
        if (!ObserveOwnedPlayback()) return;
        playbackOwner_ = {};
        iv::AbortScriptedConversation(false);
        GCIV_LOG("ConversationSync: Partner aborted synced conv#%u", id);
    }

    void PaceOwnedPlayback(bool ownsPlayback) {
        if (!ownsPlayback) {
            nativeHoldDeadline_ = 0;
            return;
        }
        const uintptr_t exe = IVHooks::Instance().GetExeBase();
        if (partnerAsm_.convId != playbackOwner_.Id() || !partnerAsm_.hostPaced || exe == 0u) return;
        // This comparison gates advancement after the current sound ends.
        // Keep the queued clip and engine preloading intact. A short
        // rolling deadline also expires if ticks stop.
        constexpr uint8_t kDeadlineCompare[] = {0x39, 0xB3, 0xD8, 0x2B, 0x00, 0x00, 0x72, 0x08};
        const bool knownBuild = exe_sites::FirstAccepted([&](const exe_sites::Build& build) {
            const auto* code = reinterpret_cast<const uint8_t*>(exe + build.convDeadline);
            return std::memcmp(code, kDeadlineCompare, sizeof(kDeadlineCompare)) == 0;
        }) != nullptr;
        if (!knownBuild) return;
        auto* base = reinterpret_cast<uint8_t*>(exe + kConvStructRva);
        int16_t nativeLine = -1;
        uint32_t deadline = 0;
        std::memcpy(&nativeLine, base + 0x2BD0u, sizeof(nativeLine));
        std::memcpy(&deadline, base + 0x2BD8u, sizeof(deadline));

        if (!partnerAsm_.HoldNextLine(nativeLine)) {
            if (nativeHoldDeadline_ != 0 && deadline == nativeHoldDeadline_) {
                std::memcpy(base + 0x2BD8u, &nativeOriginalDeadline_, sizeof(deadline));
            }
            nativeHoldDeadline_ = 0;
            return;
        }
        uint32_t gameTime = 0;
        iv::Call<void>(0x022B2DA9u, &gameTime);
        const uint32_t holdUntil = gameTime + 250u;
        if (nativeHoldDeadline_ == 0 || deadline != nativeHoldDeadline_) {
            nativeOriginalDeadline_ = deadline;
        }
        if (policy::TimeDiffMs(holdUntil, nativeOriginalDeadline_) <= 0) return;
        nativeHoldDeadline_ = holdUntil;
        std::memcpy(base + 0x2BD8u, &nativeHoldDeadline_, sizeof(deadline));
    }

#ifdef GCIV_PLAYTEST
    // Logs every change of the engine's conversation state: does a line really play here?
    void TraceNative() {
        const uintptr_t exe = IVHooks::Instance().GetExeBase();
        const auto* base = reinterpret_cast<const uint8_t*>(exe + kConvStructRva);
        if (!exe || !IsReadableMemory(base, kConvReadableLen)) return;
        int16_t line = -1;
        std::memcpy(&line, base + 0x2BD0u, sizeof(line));
        char audio[33]{}, sub[33]{};
        const uint8_t* clip = base + 0x15ECu + (line > 0 ? line : 0) * 0x70u;
        CopyAscii(audio, sizeof(audio), reinterpret_cast<const char*>(clip + 0x04u), 32);
        CopyAscii(sub, sizeof(sub), reinterpret_cast<const char*>(clip + 0x44u), 32);
        char now[160];
        std::snprintf(now, sizeof(now), "active=%d line=%d audio=%s sub=%s show=%d spk=%u flags %02X %02X %02X %02X %02X %02X", base[8],
                      line, audio, sub, base[0x2BD2u], clip[0], base[9], base[0xBu], base[0x2BD4u], clip[0x68u], clip[0x69u], clip[0x6Cu]);
        if (trace_ == now) return;
        trace_ = now;
        std::string tables;
        const auto* text = reinterpret_cast<const uint8_t*>(exe + 0x00D6BFF0u);   // see PollHostLoadedGxts
        for (uint32_t slot = 0; slot < 14u; ++slot) {
            char name[9]{};
            CopyAscii(name, sizeof(name), reinterpret_cast<const char*>(text + 0x1ECu + slot * 8u), 8);
            if (name[0]) tables += std::to_string(slot) + (text[0xF0u + slot] ? "=" : "~") + name + " ";
        }
        GCIV_LOG("ConvTrace: %s label=%d text[%s]", now, sub[0] && iv::DoesTextLabelExist(sub) ? 1 : 0, tables.c_str());
    }
    std::string trace_;
#endif

    static uint64_t NativePlaybackSignature(int16_t& line) {
        const uintptr_t exeBase = IVHooks::Instance().GetExeBase();
        if (exeBase == 0u) return 0u;
        const auto* base = reinterpret_cast<const uint8_t*>(exeBase + kConvStructRva);
        if (!IsReadableMemory(base, kConvReadableLen) || base[0x0008u] == 0u) return 0u;
        std::memcpy(&line, base + 0x2BD0u, sizeof(line));

        uint64_t hash = 14695981039346656037ULL;
        FnvByte(hash, base[0x000Au]);
        FnvByte(hash, base[0x2BD2u]);
        FnvByte(hash, base[0x2BD3u]);
        for (uint32_t i = 0; i < policy::ConversationAssembly::kMaxLines; ++i) {
            const uint8_t* clip = base + 0x15ECu + i * 0x70u;
            int32_t speaker = -1;
            std::memcpy(&speaker, clip, sizeof(speaker));
            if (speaker < 0 || clip[0x04u] == 0u) break;
            // Skip mutable audio playback fields between listener and speech flag.
            for (size_t j = 0; j < 0x68u; ++j) FnvByte(hash, clip[j]);
            FnvByte(hash, clip[0x6Cu]);
        }
        for (size_t i = 0; i < 9u * sizeof(uint32_t); ++i) FnvByte(hash, base[0x2DF0u + i]);
        for (size_t i = 0; i < 9u * 64u; ++i) FnvByte(hash, base[0x2E38u + i]);
        return hash;
    }

    static bool IsReadableMemory(const void* ptr, size_t minBytes) {
        uintptr_t a = reinterpret_cast<uintptr_t>(ptr);
        if (a < 0x10000u || a >= 0xFFFF0000u) return false;
        if (a + minBytes < a) return false;
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(ptr, &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT) return false;
        const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                               PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if ((mbi.Protect & readable) == 0) return false;
        if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
        uintptr_t regionBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        uintptr_t regionEnd  = regionBase + mbi.RegionSize;
        if (regionEnd < regionBase || regionEnd < a) return false;
        return (regionEnd - a) >= minBytes;
    }

    static void CopyAscii(char* dst, size_t dstSize, const char* src, size_t maxSrc) {
        if (!dst || dstSize == 0) return;
        dst[0] = '\0';
        size_t limit = std::min(dstSize - 1u, maxSrc);
        size_t i = 0;
        for (; i < limit; ++i) {
            unsigned char c = static_cast<unsigned char>(src[i]);
            if (c == 0) break;
            if (c < 0x20 || c > 0x7E) { dst[0] = '\0'; return; }
            dst[i] = static_cast<char>(c);
        }
        dst[i] = '\0';
    }

    static void FnvByte(uint64_t& h, uint8_t b) {
        h ^= static_cast<uint64_t>(b);
        h *= 1099511628211ULL;
    }

    static void FnvStr(uint64_t& h, const char* s) {
        for (; *s != '\0'; ++s) FnvByte(h, static_cast<uint8_t>(*s));
        FnvByte(h, 0xFFu);
    }

    static void SendSysCmd(NetClient& net, const char* body,
                           float x, float y, float z, uint8_t flag, uint32_t netId) {
        if (!net.IsConnected()) return;
        CoopCmdPayload cmd{};
        cmd.kind           = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
        cmd.targetPlayerId = 0;
        cmd.x = x; cmd.y = y; cmd.z = z;
        cmd.flag  = flag;
        cmd.netId = netId;
        std::snprintf(cmd.text, sizeof(cmd.text), "@SYS:%s", body);
        net.SendReliable(MsgType::CoopCmd, cmd);
    }

    uint32_t hostConvSeq_         = 0;
    bool     hostConvWasActive_   = false;
    uint64_t lastHostConvFp_      = 0;
    uint32_t lastHostConvId_      = 0;
    uint32_t lastHostConvLines_   = 0;
    int16_t  maxObservedHostLine_ = -1;
    uint32_t hostFirstRelayedLine_ = 0;
    bool     hostPaced_ = false;

    policy::ConversationAssembly partnerAsm_{};
    policy::ConversationSource  source_{};
    policy::ConversationPlaybackOwner playbackOwner_{};
    std::deque<EarlyFragment>   earlyFragments_;
    std::vector<PendingGxt>      partnerPendingGxts_;
    uint32_t                     nativeHoldDeadline_ = 0;
    uint32_t                     nativeOriginalDeadline_ = 0;
    policy::ConversationAbortBoundary aborts_{};
    uint32_t                     lastStartedConvMs_ = 0;
};

} // namespace gciv
