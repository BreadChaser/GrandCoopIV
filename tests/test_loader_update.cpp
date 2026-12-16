#include "server/client_file.hpp"

#include <cassert>
#include <cstdio>

using namespace gciv;
using namespace gciv::update;

static Bytes Image(uint32_t version) {
    Bytes b(3000);
    auto put = [&](size_t i, uint32_t n) { std::memcpy(&b[i], &n, 4); };
    put(0, 0x5a4d);
    put(60, 128);
    put(128, 0x4550);
    put(132, 0x0002014c);
    put(148, 0x200200e0);
    put(152, 0x10b);
    constexpr size_t section = 152 + 224;
    put(section + 16, 512);
    put(section + 20, 512);
    put(section + 36, 0x20000000);
    if (version) {
        std::memcpy(&b[section + 40], ".gciv", 5);
        put(section + 56, 512);
        put(section + 60, 1024);
        std::memcpy(&b[1024], "GCIVASI1", 8);
        put(1032, version);
        put(1036, LOADER_ABI_VERSION);
    } else {
        constexpr char legacy[] = "Grand Coop IV Loader initializing (GTA IV CE, ABI v%u)...";
        std::memcpy(&b[512], legacy, sizeof(legacy));
    }
    return b;
}

int main(int argc, char** argv) {
    static_assert(sizeof(ClientManifestReqPayload) == 12 && sizeof(ClientManifestRespPayload) == 68);
    assert(KnownFile(0) && KnownFile(1) && !KnownFile(257));
    ClientFile asi;
    assert(!ShouldFetch(asi.Manifest(LoaderId), 1));
    asi.bytes = Image(2);
    asi.hash = ComputeFnv1a64(asi.bytes.data(), asi.bytes.size());
    assert(!ShouldFetch(asi.Manifest(PayloadId), 1)); // legacy server ignores ID
    auto m = asi.Manifest(LoaderId);
    assert(ShouldFetch(m, 1) && !ShouldFetch(m, asi.hash));
    assert(LoaderVersion(Image(0)) == 0);
    {   // v1.0.1-v1.0.8 loaders named CE 1.2.0.59 in their banner (regression: Partner never upgraded).
        auto old = Image(0);
        constexpr char banner[] = "Grand Coop IV Loader initializing (GTA IV CE 1.2.0.59, ABI v%u)...";
        std::memset(&old[512], 0, 80);
        std::memcpy(&old[512], banner, sizeof(banner));
        assert(LoaderVersion(old) == 0);
        std::memset(&old[512], 0, 80);
        assert(!LoaderVersion(old));
    }
    assert(VerifyUpgrade(m, asi.bytes, 1, 0));
    assert(VerifyUpgrade(m, asi.bytes, 1, 1));
    assert(!VerifyUpgrade(m, asi.bytes, 1, 2) && !VerifyUpgrade(m, asi.bytes, 1, 3));
    auto bad = asi.bytes;
    bad.back() ^= 1;
    assert(!VerifyUpgrade(m, bad, 1, 0));
    bad.pop_back();
    assert(!VerifyUpgrade(m, bad, 1, 0));
    for (auto i : {0, 60, 128, 132, 152, 1024, 1036}) {
        bad = asi.bytes;
        bad[i] ^= 0x80;
        assert(!LoaderVersion(bad));
    }
    bad = asi.bytes;
    bad[63] = 0xff;
    assert(!LoaderVersion(bad));
    bad = asi.bytes;
    bad.resize(1300);
    assert(!LoaderVersion(bad));
    auto invalid = m;
    ++invalid.totalChunks;
    assert(!ShouldFetch(invalid, 1));
    invalid = m;
    invalid.totalBytes = UINT32_MAX;
    assert(!ShouldFetch(invalid, 1));
    invalid = m;
    invalid.chunkSize = 0;
    assert(!ShouldFetch(invalid, 1));

    LoaderDownload dl;
    dl.Begin(m);
    assert(dl.Request().count == 3);
    ClientChunkDataPayload chunk{};
    auto accept = [&] { return dl.Accept(reinterpret_cast<const uint8_t*>(&chunk), sizeof(chunk)); };
    chunk.dataLen = PAYLOAD_CHUNK_BYTES;
    assert(!accept());
    chunk.payloadHash = m.payloadHash;
    for (unsigned i : {1, 0, 2}) {
        chunk.chunkIndex = i;
        const size_t offset = i * PAYLOAD_CHUNK_BYTES;
        chunk.dataLen = std::min<size_t>(PAYLOAD_CHUNK_BYTES, asi.bytes.size() - offset);
        std::memcpy(chunk.data, &asi.bytes[offset], chunk.dataLen);
        assert(!dl.Accept(reinterpret_cast<const uint8_t*>(&chunk), sizeof(chunk)-PAYLOAD_CHUNK_BYTES));
        --chunk.dataLen;
        assert(!accept());
        ++chunk.dataLen;
        assert(accept() && !accept());
        if (i == 1) assert(dl.Request().startChunk == 0 && dl.Request().count == 1);
    }
    assert(dl.Complete() && dl.bytes == asi.bytes);

    if (argc == 3) {
        ClientFile loader, payload;
        assert(loader.Refresh(argv[1], true) && payload.Refresh(argv[2]));
        assert(VerifyUpgrade(loader.Manifest(LoaderId), loader.bytes, 0, 0));
        assert(!VerifyUpgrade(payload.Manifest(LoaderId), payload.bytes, 0, 0));
        std::printf("Compiled ASI version %u verified, payload DLL rejected\n", *LoaderVersion(loader.bytes));
    }
    std::puts("Loader update checks ALL PASS");
}
