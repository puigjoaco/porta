#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>

class CameraPacketizer
{
public:
    static constexpr int Chunk = 768, Header = 24, MaxFrame = Chunk * 512;
    using Sender = std::function<int(const unsigned char*, int)>;

    static bool hasNal(const unsigned char* data, int length, int type)
    {
        for (int i = 0; i + 3 < length; ++i) {
            if (data[i] || data[i+1]) continue;
            int start = data[i+2] == 1 ? i+3 :
                        i+4 < length && !data[i+2] && data[i+3] == 1 ? i+4 : -1;
            if (start >= 0 && (data[start] & 31) == type) return true;
        }
        return false;
    }

    bool send(const unsigned char* frame, int length, bool key, uint64_t timestamp, const Sender& sink)
    {
        if (length < 0 || length > MaxFrame || (!frame && length) || (frame && !length)) return false;
        if (frame && !(length >= 4 && !frame[0] && !frame[1] &&
                      (frame[2] == 1 || (!frame[2] && frame[3] == 1)))) return false;
        uint32_t sequence = m_Sequence++;
        int count = frame ? (length + Chunk - 1) / Chunk : 0;
        for (int index = 0; index < std::max(1, count); ++index) {
            std::array<unsigned char, Header + Chunk> packet{};
            packet[0] = 1;
            packet[1] = frame ? (key ? 1 : 0) : 2;
            // Rotation is zero for the laptop's upright webcam; stream ID is zero.
            for (int i = 0; i < 4; ++i) packet[8+i] = sequence >> (8*i);
            packet[12] = index; packet[13] = index >> 8;
            packet[14] = count; packet[15] = count >> 8;
            for (int i = 0; i < 8; ++i) packet[16+i] = timestamp >> (8*i);
            int bytes = frame ? std::min(Chunk, length - index * Chunk) : 0;
            if (bytes) std::memcpy(packet.data() + Header, frame + index * Chunk, bytes);
            if (sink(packet.data(), Header + bytes) != 0) return false;
        }
        return true;
    }

    uint32_t sequence() const { return m_Sequence; }
    // Restarts within a session continue the host's replay window.
    void setSequence(uint32_t sequence) { m_Sequence = sequence; }

private:
    uint32_t m_Sequence = 0;
};
