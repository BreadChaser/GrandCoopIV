#pragma once

#include "protocol.hpp"

#include <array>
#include <cstddef>
#include <deque>

namespace gciv {

// Holds acknowledged gameplay events until the game can safely apply them.
class DeferredGameplayPackets {
public:
    static constexpr size_t Capacity = 512;

    struct Packet {
        PacketHeader header;
        size_t size;
        std::array<uint8_t, MAX_PACKET_BYTES - sizeof(PacketHeader)> payload;
    };

    static bool ShouldKeep(const PacketHeader& header) {
        const auto type = static_cast<MsgType>(header.type);
        return (header.flags & FLAG_RELIABLE) != 0 ||
               type == MsgType::Welcome || type == MsgType::RoleUpdate;
    }

    // Returns true when admitting this event required dropping the oldest one.
    bool Push(const PacketHeader& header, const uint8_t* data, size_t size) {
        if (!ShouldKeep(header) || size > MAX_PACKET_BYTES - sizeof(PacketHeader)) return false;
        const bool full = packets_.size() == Capacity;
        if (full) packets_.pop_front();
        auto& packet = packets_.emplace_back();
        packet.header = header;
        packet.size = size;
        std::memcpy(packet.payload.data(), data, size);
        return full;
    }

    bool Pop(Packet& packet) {
        if (packets_.empty()) return false;
        packet = packets_.front();
        packets_.pop_front();
        return true;
    }

    void Clear() { packets_.clear(); }

private:
    std::deque<Packet> packets_;
};

} // namespace gciv
