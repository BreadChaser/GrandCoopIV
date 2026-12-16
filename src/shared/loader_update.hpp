#pragma once

#include "protocol.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace gciv::update {

constexpr uint16_t PayloadId = 0;
constexpr uint16_t LoaderId = 1;
constexpr uint32_t MaxLoaderBytes = 8u * 1024 * 1024;

inline bool KnownFile(uint16_t id) {
    return id == PayloadId || id == LoaderId;
}

inline bool ShouldFetch(const ClientManifestRespPayload& m, uint64_t installedHash) {
    return m.reserved == LoaderId && m.hasPayload == 1 &&
           m.payloadHash && m.payloadHash != installedHash &&
           m.totalBytes > 1024 && m.totalBytes <= MaxLoaderBytes &&
           m.chunkSize == PAYLOAD_CHUNK_BYTES &&
           m.totalChunks == (m.totalBytes + PAYLOAD_CHUNK_BYTES - 1) / PAYLOAD_CHUNK_BYTES;
}

using Bytes = std::vector<uint8_t>;

// Only the ASI has this PE section. The payload and server contain the verification
// code too, so searching for the magic string anywhere in the binary is unsafe.
struct LoaderStamp {
    char magic[8] = {'G','C','I','V','A','S','I','1'};
    uint32_t version;
    uint32_t abi = LOADER_ABI_VERSION;
};
static_assert(sizeof(LoaderStamp) == 16);

inline std::optional<uint32_t> LoaderVersion(const Bytes& b) {
    if (b.size() <= 1024 || b.size() > MaxLoaderBytes || b[0] != 'M' || b[1] != 'Z')
        return {};
    auto word = [&](size_t i) -> uint16_t { return b[i] | (b[i+1] << 8); };
    auto dword = [&](size_t i) -> uint32_t {
        return word(i) | (static_cast<uint32_t>(word(i+2)) << 16);
    };
    const size_t pe = dword(0x3c);
    if (pe < 64 || pe > b.size() - 24 || dword(pe) != 0x4550 ||
        word(pe+4) != 0x14c || (word(pe+22) & 0x2002) != 0x2002) return {};
    const size_t sections = word(pe+6), optional = word(pe+20);
    const size_t table = pe + 24 + optional;
    if (!sections || sections > 96 || optional < 96 || table + sections * 40 > b.size() ||
        word(pe+24) != 0x10b) return {};

    std::optional<uint32_t> version;
    bool executable = false;
    for (size_t i = 0; i < sections; ++i) {
        const size_t s = table + 40*i;
        const size_t size = dword(s+16), start = dword(s+20);
        if (size && (start < table + sections*40 || start > b.size() || size > b.size()-start))
            return {};
        if (size && (dword(s+36) & 0x20000000)) executable = true;
        if (std::memcmp(&b[s], ".gciv\0\0", 8) != 0) continue;
        if (version || size < sizeof(LoaderStamp)) return {};
        LoaderStamp stamp{};
        std::memcpy(&stamp, &b[start], sizeof(stamp));
        if (std::memcmp(stamp.magic, "GCIVASI1", 8) || !stamp.version ||
            stamp.abi != LOADER_ABI_VERSION) return {};
        version = stamp.version;
    }
    if (!executable) return {};
    if (version) return version;

    // Recognize the pre-stamp 1.0.10/11 ASI only as an installed upgrade source.
    // Loaders before the version stamp: v1.0.9-v1.0.11, and v1.0.1-v1.0.8 (which named CE 1.2.0.59).
    static constexpr const char* kLegacy[] = {
        "Grand Coop IV Loader initializing (GTA IV CE, ABI v%u)...",
        "Grand Coop IV Loader initializing (GTA IV CE 1.2.0.59, ABI v%u)...",
    };
    for (const char* legacy : kLegacy) {
        const size_t n = std::strlen(legacy) + 1;
        if (std::search(b.begin(), b.end(), legacy, legacy + n) != b.end()) return 0;
    }
    return {};
}

inline bool VerifyUpgrade(const ClientManifestRespPayload& m, const Bytes& bytes,
                          uint64_t installedHash, uint32_t installedVersion) {
    return ShouldFetch(m, installedHash) && bytes.size() == m.totalBytes &&
           ComputeFnv1a64(bytes.data(), bytes.size()) == m.payloadHash &&
           LoaderVersion(bytes).value_or(0) > installedVersion;
}

// One bounded burst at a time on the gameplay socket. Only request holes again.
class LoaderDownload {
public:
    void Begin(const ClientManifestRespPayload& m) {
        manifest = m;
        bytes.resize(m.totalBytes);
        received_.assign(m.totalChunks, false);
        first_ = 0;
    }

    bool Complete() const { return first_ == received_.size(); }

    ClientChunkReqPayload Request() const {
        ClientChunkReqPayload req{manifest.payloadHash, first_, 0, 0};
        while (req.count < 16 && first_ + req.count < received_.size() &&
               !received_[first_ + req.count]) ++req.count;
        return req;
    }

    bool Accept(const uint8_t* data, size_t len) {
        constexpr size_t header = offsetof(ClientChunkDataPayload, data);
        if (len < header) return false;
        ClientChunkDataPayload chunk{};
        std::memcpy(&chunk, data, header);
        const uint32_t i = chunk.chunkIndex;
        if (chunk.payloadHash != manifest.payloadHash || i >= received_.size() || received_[i])
            return false;
        const size_t offset = static_cast<size_t>(i) * PAYLOAD_CHUNK_BYTES;
        const size_t expected = std::min<size_t>(PAYLOAD_CHUNK_BYTES, bytes.size() - offset);
        if (chunk.dataLen != expected || len < header + expected) return false;
        std::memcpy(bytes.data() + offset, data + header, expected);
        received_[i] = true;
        while (!Complete() && received_[first_]) ++first_;
        return true;
    }

    ClientManifestRespPayload manifest{};
    Bytes bytes;
private:
    std::vector<bool> received_;
    uint32_t first_ = 0;
};

} // namespace gciv::update
