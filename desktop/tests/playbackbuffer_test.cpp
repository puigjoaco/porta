#include "../app/streaming/audio/renderers/playbackbuffer.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

static void testMuteTransitions()
{
    PlaybackBuffer buffer;
    buffer.configure(48000, 2, 240, 480);
    std::vector<float> stale(480, -0.5f), fresh(480, 0.5f), output(960);
    uint64_t now = 0;
    for (int i = 0; i < 2; ++i) assert(buffer.push(stale.data(), stale.size()));
    buffer.render(output.data(), output.size(), now);

    // Exercise repeated focus changes at both the minimum and a grown target.
    for (int phase = 0; phase < 2; ++phase) {
        const auto target = buffer.target();
        const auto underruns = buffer.underruns();
        for (int cycle = 0; cycle < 8; ++cycle) {
            assert(buffer.push(stale.data(), stale.size()));
            const auto missing = buffer.missing();
            const auto recoverySilence = buffer.recoverySilence();
            const auto played = buffer.played();
            const auto caughtUp = buffer.caughtUp();
            buffer.setMuted(true);
            assert(buffer.queued() == 0);
            for (int callback = 0; callback < 100; ++callback) {
                now += 1000;
                buffer.setMuted(true); // Repeated notifications are harmless.
                assert(buffer.canPush(stale.size()));
                assert(buffer.push(stale.data(), stale.size()));
                buffer.render(output.data(), output.size(), now);
                for (float sample : output) assert(sample == 0);
                assert(buffer.queued() == 0);
            }
            buffer.setMuted(false);
            // An empty or partial resume waits without counting a new outage.
            buffer.render(output.data(), output.size(), now += 10);
            for (float sample : output) assert(sample == 0);
            assert(buffer.push(fresh.data(), fresh.size()));
            buffer.render(output.data(), output.size(), now += 10);
            for (float sample : output) assert(sample == 0);
            assert(buffer.played() == played);
            assert(buffer.target() == target && buffer.underruns() == underruns);
            assert(buffer.missing() == missing);
            assert(buffer.recoverySilence() == recoverySilence);
            for (unsigned i = fresh.size(); i < target; i += fresh.size())
                assert(buffer.push(fresh.data(), fresh.size()));
            buffer.setMuted(false); // Must not discard already resumed PCM.
            buffer.render(output.data(), output.size(), now += 10);
            assert(output[0] == 0 && output[1] == 0);
            for (unsigned f = 1; f < 48; ++f) {
                assert(std::abs(output[f * 2] - 0.5f * f / 48) < 0.000001f);
                assert(output[f * 2] == output[f * 2 + 1]);
            }
            for (unsigned i = 96; i < output.size(); ++i) assert(output[i] == 0.5f);
            assert(buffer.target() == target && buffer.underruns() == underruns);
            assert(buffer.caughtUp() == caughtUp);
        }
        while (buffer.queued()) buffer.render(output.data(), output.size(), now += 10);
        buffer.render(output.data(), output.size(), now += 10);
        assert(buffer.underruns() == underruns + 1);
        assert(buffer.target() == target + output.size()); // Real starvation still grows.
    }

    // Muting also cancels a pending stable-shrink catch-up operation.
    while (buffer.queued() < buffer.target()) assert(buffer.push(fresh.data(), fresh.size()));
    buffer.render(output.data(), output.size(), now += 10);
    assert(buffer.push(fresh.data(), fresh.size()));
    assert(buffer.push(fresh.data(), fresh.size()));
    buffer.render(output.data(), output.size(), now += 30000);
    const auto target = buffer.target();
    const auto caughtUp = buffer.caughtUp();
    const auto underruns = buffer.underruns();
    buffer.setMuted(true);
    buffer.render(output.data(), output.size(), now += 120000);
    buffer.setMuted(false);
    while (buffer.queued() < buffer.target()) assert(buffer.push(fresh.data(), fresh.size()));
    buffer.render(output.data(), output.size(), now += 10);
    assert(buffer.target() == target && buffer.underruns() == underruns);
    assert(buffer.caughtUp() == caughtUp);
}

static void testTransportBurstDuringRecovery()
{
    PlaybackBuffer buffer;
    buffer.configure(48000, 2, 240, 480);
    std::vector<float> packet(480, 0.5f), output(960);
    for (int i = 0; i < 2; ++i) assert(buffer.push(packet.data(), packet.size()));
    buffer.render(output.data(), output.size(), 0);
    buffer.render(output.data(), output.size(), 10); // Real outage, target grows.
    assert(buffer.target() == 1920);
    // Exercise the grown 40 ms target seen in the Galaxybook session.
    for (int cycle = 0; cycle < 2; ++cycle) {
        while (buffer.queued() < buffer.target()) assert(buffer.push(packet.data(), packet.size()));
        while (buffer.queued()) buffer.render(output.data(), output.size(), 10);
        buffer.render(output.data(), output.size(), 10);
    }
    assert(buffer.target() == 3840);
    const auto played = buffer.played();
    const auto underruns = buffer.underruns();
    // A Wi-Fi burst has 100 ms queued in transport, but no PCM ready. The
    // previous unconditional >30 ms drop discarded the entire recovery target.
    unsigned dropped = 0;
    for (unsigned pending = 95; pending >= 5; pending -= 5) {
        if (buffer.shouldDropTransport(pending)) ++dropped;
        else if (buffer.canPush(packet.size())) assert(buffer.push(packet.data(), packet.size()));
    }
    assert(dropped > 0 && buffer.queued() >= buffer.target());
    buffer.render(output.data(), output.size(), 20);
    assert(buffer.played() == played + output.size() && buffer.recoverySilence() == 0);
    assert(buffer.underruns() == underruns);
}

int main()
{
    testMuteTransitions();
    testTransportBurstDuringRecovery();
    PlaybackBuffer buffer;
    buffer.configure(48000, 2, 240, 480);
    std::vector<float> packet(480, 0.5f), output(960);
    buffer.render(output.data(), output.size(), 0);
    assert(buffer.underruns() == 0); // Startup is not an underrun.
    assert(buffer.push(packet.data(), packet.size()));
    buffer.render(output.data(), output.size(), 10);
    assert(buffer.queued() == 480); // Wait for a full target before starting.
    assert(buffer.push(packet.data(), packet.size()));
    buffer.render(output.data(), output.size(), 20);
    assert(buffer.queued() == 0 && buffer.underruns() == 0);
    buffer.render(output.data(), output.size(), 30);
    assert(buffer.underruns() == 1 && buffer.target() == 1920); // 20 ms recovery
    for (int i = 0; i < 100; ++i) buffer.render(output.data(), output.size(), 40 + i * 10);
    assert(buffer.underruns() == 1); // One event for a long outage.
    for (int i = 0; i < 4; ++i) assert(buffer.push(packet.data(), packet.size()));
    buffer.render(output.data(), output.size(), 2000);
    assert(buffer.underruns() == 1);
    for (uint64_t t = 2010; t <= 32000; t += 10) {
        assert(buffer.push(packet.data(), packet.size()));
        assert(buffer.push(packet.data(), packet.size()));
        buffer.render(output.data(), output.size(), t);
    }
    assert(buffer.target() == 1440); // Shrink by one packet after 30 stable seconds.
    for (int j = 0; j < 20; ++j) {
        buffer.render(output.data(), output.size(), 33000 + j * 100);
        for (unsigned i = 0; i < buffer.target() / packet.size(); ++i)
            assert(buffer.push(packet.data(), packet.size()));
        buffer.render(output.data(), output.size(), 33010 + j * 100);
        while (buffer.queued()) buffer.render(output.data(), output.size(), 33020 + j * 100);
    }
    assert(buffer.target() == 3840); // Hard 40 ms cap, even under recurring jitter.
    assert(buffer.maxTarget() == 3840);
    // Stable shrink must reduce PCM age, rather than displacing the backlog.
    PlaybackBuffer recover;
    recover.configure(48000, 2, 240, 480);
    for (int i = 0; i < 2; ++i) assert(recover.push(packet.data(), packet.size()));
    recover.render(output.data(), output.size(), 0);
    recover.render(output.data(), output.size(), 10); // Grow to 20 ms.
    for (int i = 0; i < 4; ++i) assert(recover.push(packet.data(), packet.size()));
    recover.render(output.data(), output.size(), 20);
    for (uint64_t t = 30; t <= 92000; t += 10) {
        assert(recover.push(packet.data(), packet.size()));
        assert(recover.push(packet.data(), packet.size()));
        recover.render(output.data(), output.size(), t);
    }
    assert(recover.target() == 960 && recover.underruns() == 1);
    assert(recover.caughtUp() == 960); // Removed exactly the added 10 ms smoothly.
    assert(recover.queued() == 0);
    // A tone remains continuous across callbacks and gradual catch-up.
    PlaybackBuffer tone;
    tone.configure(48000, 2, 240, 480);
    unsigned phase = 0;
    auto tonePacket = [&] {
        for (unsigned f = 0; f < 240; ++f, ++phase)
            packet[f * 2] = packet[f * 2 + 1] = 0.5f * std::sin(phase * 0.1308996939);
        assert(tone.push(packet.data(), packet.size()));
    };
    tonePacket(); tonePacket();
    tone.render(output.data(), output.size(), 0);
    tone.render(output.data(), output.size(), 10);
    for (int i = 0; i < 4; ++i) tonePacket();
    tone.render(output.data(), output.size(), 20);
    float previous = output.back();
    for (uint64_t t = 30; t <= 92000; t += 10) {
        tonePacket(); tonePacket();
        tone.render(output.data(), output.size(), t);
        for (unsigned f = 0; f < 480; ++f) {
            assert(std::abs(output[f * 2] - previous) < 0.067f);
            assert(output[f * 2] == output[f * 2 + 1]);
            previous = output[f * 2];
        }
    }
    assert(tone.target() == 960 && tone.caughtUp() == 960 && tone.underruns() == 1);
    // Non-5 ms packets and multichannel configurations use the same time bounds.
    PlaybackBuffer surround;
    surround.configure(48000, 6, 480, 960);
    assert(surround.target() == 5760);
    std::cout << "Playback mute/resume, startup, real underruns, recovery, stable shrink, bounds and 10 ms/5.1 passed\n";
}
