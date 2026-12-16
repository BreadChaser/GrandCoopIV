#pragma once

#include "client_file_io.hpp"
#include "net_client.hpp"
#include "../shared/loader_update.hpp"
#include "../shared/manifest_attempts.hpp"

namespace gciv {

// Driven exclusively by the payload on the game thread. No callbacks or worker
// threads can outlive a hot reload. Receive never touches the filesystem.
class LoaderUpdater {
public:
    bool Tick(NetClient& net, uint32_t now) {
        if (state_ == State::Done) return false;
        if (state_ == State::Start) {
            path_ = Logger::Instance().GetAsiDir() + "GrandCoopIV.asi";
            update::Bytes current;
            if (!ReadFileBytes(path_, current, update::MaxLoaderBytes)) return Stop("cannot read ASI");
            const auto version = update::LoaderVersion(current);
            if (!version) return Stop("unrecognized local ASI");
            version_ = *version;
            hash_ = ComputeFnv1a64(current.data(), current.size());
            state_ = State::Manifest;
        }
        if (state_ == State::Manifest) {
            if (!attempts_.Due(now)) return false;
            if (attempts_.Exhausted()) return Stop("manifest timeout");
            net.SendUnreliable(MsgType::ClientManifestReq,
                               ClientManifestReqPayload{hash_, LOADER_ABI_VERSION, update::LoaderId});
            attempts_.Record(now, 0);
            return false;
        }
        if (dl_.Complete()) {
            const bool installed = Install();
            Stop(installed ? "Co-op loader updated - restart GTA IV to finish" : "ASI unchanged");
            return installed;
        }
        if (now - progressMs_ > 15000) return Stop("download timeout");
        auto req = dl_.Request();
        if (req.startChunk >= requestedEnd_ || now - requestMs_ >= 300) {
            net.SendUnreliable(MsgType::ClientChunkReq, req);
            requestedEnd_ = req.startChunk + req.count;
            requestMs_ = now;
        }
        return false;
    }

    void Receive(MsgType type, const uint8_t* data, size_t len, uint32_t now) {
        if (state_ == State::Manifest && type == MsgType::ClientManifestResp &&
            len == sizeof(ClientManifestRespPayload)) {
            ClientManifestRespPayload m{};
            std::memcpy(&m, data, sizeof(m));
            if (!update::ShouldFetch(m, hash_)) {
                Stop(m.reserved == update::LoaderId && m.payloadHash == hash_
                     ? "ASI current" : "no valid loader manifest");
                return;
            }
            GCIV_LOG("Loader update: downloading %u bytes", m.totalBytes);
            dl_.Begin(m);
            progressMs_ = now;
            state_ = State::Download;
        } else if (state_ == State::Download && type == MsgType::ClientChunkData &&
                   dl_.Accept(data, len)) {
            progressMs_ = now;
        }
    }

private:
    bool Stop(const char* reason) {
        GCIV_LOG("Loader update: %s", reason);
        state_ = State::Done;
        dl_ = {};
        return false;
    }

    bool Install() {
        if (!update::VerifyUpgrade(dl_.manifest, dl_.bytes, hash_, version_)) {
            GCIV_LOG("Loader update: rejected invalid or non-newer ASI (local version %u)", version_);
            return false;
        }
        const auto tmp = path_ + "." + std::to_string(GetCurrentProcessId()) + ".tmp";
        const auto backup = path_ + ".old";
        HANDLE file = CreateFileA(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            GCIV_LOG("Loader update: cannot create temporary file in plugins (error %lu)", GetLastError());
            return false;
        }
        DWORD written = 0;
        bool ok = WriteFile(file, dl_.bytes.data(), dl_.manifest.totalBytes, &written, nullptr) &&
                  written == dl_.bytes.size() && FlushFileBuffers(file);
        ok = CloseHandle(file) && ok;
        update::Bytes check;
        // Check the saved bytes and ensure the installed file didn't change during download.
        if (!ok || !ReadFileBytes(tmp, check, update::MaxLoaderBytes) || check != dl_.bytes ||
            !ReadFileBytes(path_, check, update::MaxLoaderBytes) ||
            ComputeFnv1a64(check.data(), check.size()) != hash_) {
            GCIV_LOG("Loader update: temporary write failed or installed ASI changed");
        } else if (!MoveFileExA(path_.c_str(), backup.c_str(), MOVEFILE_WRITE_THROUGH)) {
            GCIV_LOG("Loader update: cannot rename ASI (error %lu)", GetLastError());
        } else if (MoveFileExA(tmp.c_str(), path_.c_str(), MOVEFILE_WRITE_THROUGH)) {
            return true;
        } else {
            GCIV_LOG("Loader update: cannot install ASI (error %lu), rolling back", GetLastError());
            if (!MoveFileExA(backup.c_str(), path_.c_str(), MOVEFILE_WRITE_THROUGH)) {
                GCIV_LOG("Loader update: rollback failed (error %lu), previous ASI in .old", GetLastError());
                return false;
            }
        }
        DeleteFileA(tmp.c_str());
        return false;
    }

    enum class State { Start, Manifest, Download, Done };
    State state_ = State::Start;
    std::string path_;
    uint64_t hash_ = 0;
    uint32_t version_ = 0;
    ManifestAttempts attempts_;
    update::LoaderDownload dl_;
    uint32_t progressMs_ = 0, requestMs_ = 0, requestedEnd_ = 0;
};

} // namespace gciv
