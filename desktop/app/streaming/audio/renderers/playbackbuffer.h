#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

// Device callback and producer access this under SDL's audio-device lock.
// Units are interleaved float samples; times use SDL's monotonic millisecond clock.
class PlaybackBuffer
{
public:
    void configure(unsigned rate, unsigned channels, unsigned packetFrames, unsigned deviceFrames)
    {
        m_Channels = channels;
        m_Packet = packetFrames * channels;
        m_Min = std::max(packetFrames * 2, deviceFrames) * channels;
        m_Max = std::max(m_Min, rate * 40 / 1000 * channels);
        m_Step = std::max(m_Packet, deviceFrames * channels);
        m_Target = m_Min;
        m_Data.resize(m_Max + m_Step + m_Packet);
        m_Last.resize(channels);
        m_FadeFrames = std::max(1u, rate / 1000); // 1 ms at a discontinuity
    }

    void setMuted(bool muted)
    {
        if (m_Muted == muted) return;
        m_Muted = muted;
        // Intentional silence is not starvation. Discard pre-mute PCM and any
        // pending clock catch-up; resume from fresh PCM with the normal fade-in.
        m_Read = m_Size = m_Catchup = m_FadeIn = 0;
        std::fill(m_Last.begin(), m_Last.end(), 0.0f);
        m_Rebuffering = true;
        m_Started = m_Shrunk = false;
    }

    // Transport catch-up must not discard the packets needed to leave recovery.
    // The transport queue can burst after a roam or scheduler pause while PCM
    // is empty. Fill the current target before dropping older queued packets.
    bool shouldDropTransport(unsigned pendingMs) const { return pendingMs > 30 && m_Size >= m_Target; }

    bool canPush(unsigned count) const { return m_Muted || m_Size + count <= m_Target + m_Packet; }
    bool push(const float* data, unsigned count)
    {
        if (m_Muted) return true;
        if (m_Size + count > m_Data.size()) return false;
        for (unsigned i = 0; i < count; ++i)
            m_Data[(m_Read + m_Size + i) % m_Data.size()] = data[i];
        m_Size += count;
        m_MaxQueued = std::max(m_MaxQueued, m_Size);
        return true;
    }

    void render(float* output, unsigned count, uint64_t now)
    {
        std::fill(output, output + count, 0.0f);
        if (m_Muted) return;
        // A recovery is counted once, rather than on every silent device period.
        if (m_Rebuffering) {
            if (m_Size < m_Target) {
                if (m_Started) m_RecoverySilence += count;
                return;
            }
            m_Rebuffering = false;
            m_Started = true;
            m_StableSince = now;
            m_FadeIn = m_FadeFrames;
        }
        const unsigned copied = std::min(count, m_Size);
        unsigned consumed = copied;
        if (copied == count && m_Catchup && m_Size > count) {
            // Recover the stream clock smoothly at <=0.4% above nominal speed.
            // Lowering only the cap would move old audio to the transport queue.
            const unsigned frames = count / m_Channels;
            const unsigned extraFrames = std::min({m_Catchup / m_Channels,
                (m_Size - count) / m_Channels, std::max(1u, frames / 250)});
            consumed += extraFrames * m_Channels;
            for (unsigned f = 0; f < frames; ++f) {
                const double position = double(f) * (frames + extraFrames) / frames;
                const unsigned index = unsigned(position);
                const float fraction = float(position - index);
                for (unsigned c = 0; c < m_Channels; ++c) {
                    const float a = m_Data[(m_Read + index * m_Channels + c) % m_Data.size()];
                    const float b = m_Data[(m_Read + std::min(index + 1, frames + extraFrames - 1) * m_Channels + c) % m_Data.size()];
                    output[f * m_Channels + c] = a + (b - a) * fraction;
                }
            }
            m_Catchup -= extraFrames * m_Channels;
            m_CaughtUp += extraFrames * m_Channels;
        }
        else {
            for (unsigned i = 0; i < copied; ++i)
                output[i] = m_Data[(m_Read + i) % m_Data.size()];
        }
        m_Read = (m_Read + consumed) % m_Data.size();
        m_Size -= consumed;
        if (m_FadeIn) {
            const unsigned frames = std::min(copied / m_Channels, m_FadeIn);
            for (unsigned f = 0; f < frames; ++f) {
                const float gain = float(m_FadeFrames - m_FadeIn + f) / m_FadeFrames;
                for (unsigned c = 0; c < m_Channels; ++c) output[f * m_Channels + c] *= gain;
            }
            m_FadeIn -= frames;
        }
        if (copied < count) {
            m_Catchup = 0;
            ++m_Underruns;
            m_Missing += count - copied;
            m_Target = std::min(m_Max, m_Target + m_Step);
            m_MaxTarget = std::max(m_MaxTarget, m_Target);
            m_Rebuffering = true;
            // Repeated failed shrink attempts back off, avoiding periodic gaps.
            if (m_Shrunk && now - m_LastShrink < 10000)
                m_StableWindow = std::min(uint64_t(120000), m_StableWindow * 2);
            m_Shrunk = false;
            // Fade the last available millisecond to silence, avoiding a click.
            const unsigned frames = std::min(m_FadeFrames, copied / m_Channels);
            for (unsigned f = 0; f < frames; ++f)
                for (unsigned c = 0; c < m_Channels; ++c)
                    output[copied - frames * m_Channels + f * m_Channels + c] *= float(frames - f) / frames;
            if (!copied) {
                const unsigned frames = std::min(m_FadeFrames, count / m_Channels);
                for (unsigned f = 0; f < frames; ++f)
                    for (unsigned c = 0; c < m_Channels; ++c)
                        output[f * m_Channels + c] = m_Last[c] * float(frames - f) / frames;
            }
        }
        else if (m_Target > m_Min && now - m_StableSince >= m_StableWindow) {
            const unsigned previousTarget = m_Target;
            m_Target = std::max(m_Min, m_Target - m_Packet);
            m_Catchup += previousTarget - m_Target;
            m_StableSince = m_LastShrink = now;
            m_Shrunk = true;
        }
        for (unsigned c = 0; c < m_Channels; ++c) m_Last[c] = output[count - m_Channels + c];
        m_Played += copied;
    }

    unsigned target() const { return m_Target; }
    unsigned queued() const { return m_Size; }
    unsigned maxQueued() const { return m_MaxQueued; }
    unsigned maxTarget() const { return std::max(m_Min, m_MaxTarget); }
    uint64_t underruns() const { return m_Underruns; }
    uint64_t missing() const { return m_Missing; }
    uint64_t caughtUp() const { return m_CaughtUp; }
    uint64_t recoverySilence() const { return m_RecoverySilence; }
    uint64_t played() const { return m_Played; }

private:
    std::vector<float> m_Data, m_Last;
    unsigned m_Channels = 0, m_Packet = 0, m_Min = 0, m_Max = 0, m_Step = 0;
    unsigned m_Target = 0, m_Catchup = 0, m_MaxTarget = 0, m_MaxQueued = 0;
    unsigned m_Read = 0, m_Size = 0, m_FadeFrames = 0, m_FadeIn = 0;
    uint64_t m_StableSince = 0, m_LastShrink = 0, m_StableWindow = 30000;
    uint64_t m_Underruns = 0, m_Missing = 0, m_Played = 0, m_RecoverySilence = 0, m_CaughtUp = 0;
    bool m_Rebuffering = true, m_Shrunk = false, m_Started = false, m_Muted = false;
};
