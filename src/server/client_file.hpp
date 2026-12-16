#pragma once

#include "shared/loader_update.hpp"

#include <cinttypes>
#include <cstdio>
#include <fstream>
#include <string>
#include <sys/stat.h>

namespace gciv {

struct FileStatInfo {
    bool exists = false;
    uint64_t size = 0;
    int64_t mtimeSec = 0;
    int64_t mtimeNsec = 0;
};

inline FileStatInfo statFile(const std::string& path) {
    FileStatInfo info{};
    if (path.empty()) return info;
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) {
        return info;
    }
#ifdef _WIN32
    if ((st.st_mode & _S_IFREG) == 0) {
        return info;
    }
#else
    if (!S_ISREG(st.st_mode)) {
        return info;
    }
#endif
    info.exists = true;
    info.size = (st.st_size > 0) ? static_cast<uint64_t>(st.st_size) : 0;
    info.mtimeSec = static_cast<int64_t>(st.st_mtime);
#if !defined(_WIN32) && defined(__linux__)
    info.mtimeNsec = static_cast<int64_t>(st.st_mtim.tv_nsec);
#else
    info.mtimeNsec = 0;
#endif
    return info;
}

inline bool readPayloadFileBytes(const std::string& path, std::vector<uint8_t>& outBytes) {
    static constexpr std::streamoff MIN_PAYLOAD_BYTES = 1024;
    static constexpr std::streamoff MAX_PAYLOAD_BYTES = 64 * 1024 * 1024;

    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return false;
    }
    std::streamoff fileSize = in.tellg();
    if (fileSize <= MIN_PAYLOAD_BYTES || fileSize > MAX_PAYLOAD_BYTES) {
        return false;
    }
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(fileSize));
    if (!in.read(reinterpret_cast<char*>(buf.data()), fileSize)) {
        return false;
    }
    outBytes = std::move(buf);
    return true;
}

struct ClientFile {
    std::string path;
    FileStatInfo stat{};
    update::Bytes bytes;
    uint64_t hash = 0;

    uint32_t Chunks() const {
        return static_cast<uint32_t>((bytes.size() + PAYLOAD_CHUNK_BYTES - 1) / PAYLOAD_CHUNK_BYTES);
    }

    ClientManifestRespPayload Manifest(uint16_t id) const {
        ClientManifestRespPayload resp{};
        resp.reserved = static_cast<uint8_t>(id);
        resp.hasPayload = !bytes.empty();
        resp.payloadHash = hash;
        resp.totalBytes = static_cast<uint32_t>(bytes.size());
        resp.totalChunks = Chunks();
        resp.chunkSize = PAYLOAD_CHUNK_BYTES;
        return resp;
    }

    bool Refresh(const std::string& candidate, bool loader = false) {
        const auto st = statFile(candidate);
        if (!st.exists || st.size <= 1024 || (loader && st.size > update::MaxLoaderBytes)) {
            if (loader) *this = {};
            return false;
        }
        if (candidate == path && st.size == stat.size && st.mtimeSec == stat.mtimeSec &&
            st.mtimeNsec == stat.mtimeNsec) return false;
        update::Bytes next;
        if (!readPayloadFileBytes(candidate, next) || next.size() != st.size ||
            (loader && !update::LoaderVersion(next).value_or(0))) return false;
        path = candidate;
        stat = st;
        const auto nextHash = ComputeFnv1a64(next.data(), next.size());
        if (!bytes.empty() && hash == nextHash) return false;
        hash = nextHash;
        bytes.swap(next);
        std::printf("[GrandCoopIV] Loaded client %s '%s' (%u bytes, %u chunks, hash=0x%016" PRIx64 ")\n",
                    loader ? "loader" : "payload", path.c_str(), static_cast<unsigned>(bytes.size()),
                    Chunks(), hash);
        std::fflush(stdout);
        return true;
    }
};

} // namespace gciv
