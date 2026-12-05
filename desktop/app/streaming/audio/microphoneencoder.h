#pragma once

#include <opus.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>

// Protocol v1 uses 20 ms VOIP; negotiated v2 uses 5 ms restricted-low-delay Opus.
// This class also assembles arbitrary capture reads without padding partial frames.
class MicrophoneEncoder
{
public:
    static constexpr int SampleRate = 48000;
    static constexpr int FrameSamples = 960;
    static constexpr int MaxPacket = 1024;
    using Sender = std::function<int(const unsigned char*, int, uint32_t, uint64_t)>;

    // Restarts within a session continue the host's replay window.
    explicit MicrophoneEncoder(uint32_t sequence = 0, uint64_t timestamp = 0, unsigned version = 1)
        : m_Sequence(sequence), m_Timestamp(timestamp), m_FrameSamples(version == 2 ? 240 : 960)
    {
        int error;
        m_Encoder = opus_encoder_create(SampleRate, 1, version == 2 ? OPUS_APPLICATION_RESTRICTED_LOWDELAY : OPUS_APPLICATION_VOIP, &error);
        if (m_Encoder && opus_encoder_ctl(m_Encoder, OPUS_SET_BITRATE(version == 2 ? 48000 : 40000)) != OPUS_OK) {
            opus_encoder_destroy(m_Encoder);
            m_Encoder = nullptr;
        }
    }

    ~MicrophoneEncoder() { if (m_Encoder) opus_encoder_destroy(m_Encoder); }
    MicrophoneEncoder(const MicrophoneEncoder&) = delete;
    MicrophoneEncoder& operator=(const MicrophoneEncoder&) = delete;
    bool isValid() const { return m_Encoder != nullptr; }
    // Polled before every encode; true resets codec state (the host decoder restarted).
    void setResetRequest(std::function<bool()> resetRequested) { m_ResetRequested = std::move(resetRequested); }

    bool push(const opus_int16* samples, int count, const Sender& send)
    {
        if (!isValid() || count < 0 || (count && !samples)) return false;
        while (count > 0) {
            int copied = std::min(count, m_FrameSamples - m_Filled);
            std::copy_n(samples, copied, m_Frame.data() + m_Filled);
            samples += copied;
            count -= copied;
            m_Filled += copied;
            if (m_Filled == m_FrameSamples) {
                if (m_ResetRequested && m_ResetRequested()) opus_encoder_ctl(m_Encoder, OPUS_RESET_STATE);
                std::array<unsigned char, MaxPacket> packet;
                int length = opus_encode(m_Encoder, m_Frame.data(), m_FrameSamples,
                                         packet.data(), packet.size());
                if (length <= 0 || send(packet.data(), length, m_Sequence, m_Timestamp) != 0) return false;
                ++m_Sequence;
                m_Timestamp += m_FrameSamples;
                m_Filled = 0;
            }
        }
        return true;
    }

    // Keep timestamps honest when a stalled capture worker drops old speech.
    void discard(uint64_t samples)
    {
        m_Timestamp += samples + m_Filled;
        m_Filled = 0;
        if (m_Encoder) opus_encoder_ctl(m_Encoder, OPUS_RESET_STATE);
    }

    // STOP consumes a sequence so a later restart is newer than the host's boundary.
    void stop(const Sender& send) { send(nullptr, 0, m_Sequence++, m_Timestamp); }
    uint32_t sequence() const { return m_Sequence; }
    uint64_t timestamp() const { return m_Timestamp; }

private:
    OpusEncoder* m_Encoder = nullptr;
    std::function<bool()> m_ResetRequested;
    std::array<opus_int16, FrameSamples> m_Frame;
    int m_Filled = 0;
    uint32_t m_Sequence;
    uint64_t m_Timestamp;
    const int m_FrameSamples;
};
