#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace gciv {

inline bool ReadFileBytes(const std::string& path, std::vector<uint8_t>& out, long limit = 32 * 1024 * 1024) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;
    if (std::fseek(fp, 0, SEEK_END) != 0) {
        std::fclose(fp);
        return false;
    }
    long sz = std::ftell(fp);
    if (sz <= 0 || sz > limit) {
        std::fclose(fp);
        return false;
    }
    std::rewind(fp);
    out.resize(static_cast<size_t>(sz));
    size_t got = std::fread(out.data(), 1, static_cast<size_t>(sz), fp);
    std::fclose(fp);
    return got == static_cast<size_t>(sz);
}

} // namespace gciv
