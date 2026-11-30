// g++ -std=c++17 -fPIC -DHAVE_PULSE_MICROPHONE tests/microphone_test.cpp
//   app/streaming/audio/{microphone,microphonemute}.cpp
//   $(pkg-config --cflags --libs Qt6Core sdl2 opus libpulse) -o microphone_test
#include "../app/streaming/audio/microphone.h"
#include "../app/streaming/audio/microphonemute.h"
#include "../moonlight-common-c/moonlight-common-c/src/MicrophoneProtocol.h"
#include <QCoreApplication>
#include <SDL.h>
#include <cassert>
#include <chrono>
#include <iostream>
#include <vector>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    MicrophoneMuteState mute;
    assert(mute.update(true, false, true) == MicrophoneMuteState::None);
    assert(mute.update(true, true, false) == MicrophoneMuteState::None);
    assert(mute.update(true, true, true) == MicrophoneMuteState::Muted);
    assert(mute.update(true, true, true) == MicrophoneMuteState::None);
    assert(mute.update(true, true, false) == MicrophoneMuteState::Unmuted);
    assert(mute.update(true, true, false) == MicrophoneMuteState::None);
    assert(mute.update(true, true, true) == MicrophoneMuteState::Muted);
    assert(mute.update(false, true, true) == MicrophoneMuteState::Unmuted);
    assert(mute.update(false, true, true) == MicrophoneMuteState::None);
    assert(mute.update(true, true, true) == MicrophoneMuteState::Muted);
    assert(mute.update(true, false, false) == MicrophoneMuteState::Unmuted);
    MicrophoneEncoder split, whole;
    assert(split.isValid() && whole.isValid());
    std::vector<opus_int16> pcm(960 * 3);
    for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = (i % 100) * 100;
    std::vector<std::vector<unsigned char>> expected;
    auto reference = [&](const unsigned char* packet, int length, uint32_t, uint64_t) {
        expected.emplace_back(packet, packet + length);
        return 0;
    };
    assert(whole.push(pcm.data(), pcm.size(), reference));
    int packets = 0, error;
    OpusDecoder* decoder = opus_decoder_create(48000, 1, &error);
    assert(decoder && error == OPUS_OK);
    auto sink = [&](const unsigned char* packet, int length, uint32_t sequence, uint64_t timestamp) {
        assert(sequence == static_cast<uint32_t>(packets));
        assert(timestamp == static_cast<uint64_t>(packets * 960));
        assert(length > 0 && length <= 1024);
        assert(expected[packets] == std::vector<unsigned char>(packet, packet + length));
        assert(opus_packet_get_nb_samples(packet, length, 48000) == 960);
        std::array<opus_int16, 960> decoded;
        assert(opus_decode(decoder, packet, length, decoded.data(), decoded.size(), 0) == 960);
        unsigned char wire[1040];
        assert(buildMicrophoneFrame(wire, packet, length, sequence, timestamp) == length + 16);
        assert(wire[0] == 1 && wire[1] == 1 && wire[2] == 0xC0 && wire[3] == 0x03);
        for (int i = 0; i < 4; ++i) assert(wire[4+i] == ((sequence >> (8*i)) & 0xff));
        for (int i = 0; i < 8; ++i) assert(wire[8+i] == ((timestamp >> (8*i)) & 0xff));
        ++packets;
        return 0;
    };
    assert(split.push(pcm.data(), 511, sink) && packets == 0);
    assert(split.push(pcm.data() + 511, 1, sink) && packets == 0);
    assert(split.push(pcm.data() + 512, 2000, sink) && packets == 2);
    assert(split.push(pcm.data() + 2512, pcm.size() - 2512, sink) && packets == 3);
    assert(!split.push(nullptr, 1, sink));
    assert(!split.push(pcm.data(), -1, sink));
    assert(split.push(pcm.data(), 100, sink) && packets == 3);
    split.discard(4800);
    assert(split.push(pcm.data(), 960, [&](const unsigned char*, int, uint32_t sequence, uint64_t timestamp) {
        assert(sequence == 3 && timestamp == 3 * 960 + 100 + 4800);
        return 0;
    }));
    assert(!split.push(pcm.data(), 960, [](const unsigned char*, int, uint32_t, uint64_t) { return -1; }));
    opus_decoder_destroy(decoder);

    // Normal runs use SDL's synthetic silence, never the user's real microphone.
    // The private PipeWire smoke explicitly opts in with its isolated Pulse server.
    bool privatePulse = qEnvironmentVariableIsSet("PORTA_MIC_PRIVATE_CAPTURE");
    if (privatePulse) {
        auto privateRoot = qgetenv("PORTA_MIC_PRIVATE_ROOT");
        assert(privateRoot.startsWith('/') && qgetenv("PULSE_SERVER").startsWith("unix:" + privateRoot + '/'));
        qputenv("SDL_AUDIODRIVER", "pulseaudio");
    }
    else qputenv("SDL_AUDIODRIVER", "dummy");
    assert(SDL_InitSubSystem(SDL_INIT_AUDIO) == 0); // Playback's subsystem reference.
    SDL_AudioSpec wanted = {}, have = {};
    wanted.freq = 48000; wanted.format = AUDIO_S16SYS; wanted.channels = 1; wanted.samples = 480;
    auto playback = SDL_OpenAudioDevice(nullptr, 0, &wanted, &have, 0);
    if (!playback) std::cerr << SDL_GetError() << '\n';
    assert(playback != 0);
    if (privatePulse) SDL_PauseAudioDevice(playback, 0); // Clock the private null sink's monitor.
    std::atomic<int> sent{0};
    uint64_t previousTimestamp = 0;
    auto started = std::chrono::steady_clock::now();
    MicrophoneCapture capture([&](const unsigned char* packet, int length, uint32_t sequence, uint64_t timestamp) {
        assert(sequence == static_cast<uint32_t>(sent.load()));
        if (privatePulse) {
            assert(timestamp >= static_cast<uint64_t>(sent.load()) * 960);
            if (sent > 0) assert(timestamp >= previousTimestamp + (length ? 960 : 0));
        }
        else assert(timestamp == static_cast<uint64_t>(sent.load()) * 960);
        if (!length) { assert(packet == nullptr); return 0; }
        previousTimestamp = timestamp;
        assert(opus_packet_get_nb_samples(packet, length, 48000) == 960);
        assert(length > 0 && length <= 1024);
        ++sent;
        return 0;
    });
    capture.start();
    if (privatePulse) {
        for (int i = 0; sent == 0 && i < 300 && capture.isRunning(); ++i) QThread::msleep(10);
    }
    int initialSent = sent;
    QThread::msleep(1200);
    capture.stop();
    assert(!capture.isRunning());
    std::cout << "Capture interval: " << (sent - initialSent) << " frames / 1200 ms\n" << std::flush;
    assert(sent - initialSent >= 40 && sent - initialSent <= 70);
    assert(SDL_WasInit(SDL_INIT_AUDIO));
    assert(SDL_GetAudioDeviceStatus(playback) == (privatePulse ? SDL_AUDIO_PLAYING : SDL_AUDIO_PAUSED));
    SDL_CloseAudioDevice(playback);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    assert(!SDL_WasInit(SDL_INIT_AUDIO));
    int stoppedCount = sent;
    QThread::msleep(40);
    assert(sent == stoppedCount);
    MicrophoneCapture cancelled([](const unsigned char*, int, uint32_t, uint64_t) { assert(false); return -1; });
    cancelled.stop(); cancelled.start(); cancelled.wait();
    assert(!SDL_WasInit(SDL_INIT_AUDIO));
    if (!privatePulse) {
        qputenv("SDL_AUDIODRIVER", "porta-nonexistent-audio-driver");
        MicrophoneCapture unavailable([](const unsigned char*, int, uint32_t, uint64_t) { assert(false); return -1; });
        unavailable.start(); unavailable.wait();
        assert(!SDL_WasInit(SDL_INIT_AUDIO));
    }
    // Session toggles restart the same worker, including after an open failure.
    if (!privatePulse) {
        std::atomic<unsigned> active{0}, samples{0}, failures{0};
        // The host keeps its replay boundary across STOP, so every packet,
        // including STOP and the first after a restart, must be newer.
        bool anySequence = false; uint32_t lastSequence = 0; uint64_t lastTimestamp = 0;
        MicrophoneCapture retry([&](const unsigned char*, int length, uint32_t sequence, uint64_t timestamp) {
            assert(!anySequence || (sequence == lastSequence + 1 && timestamp >= lastTimestamp));
            anySequence = true; lastSequence = sequence; lastTimestamp = timestamp;
            if (length) ++samples;
            return 0;
        });
        retry.stateChanged = [&](bool on) { if (on) ++active; else ++failures; };
        retry.begin(); retry.wait(); // The invalid backend above must report unavailable.
        assert(failures == 1 && active == 0);
        qputenv("SDL_AUDIODRIVER", "dummy");
        for (int cycle = 0; cycle < 2; ++cycle) {
            samples = 0;
            retry.begin();
            for (int i = 0; i < 100 && samples < 3; ++i) QThread::msleep(10);
            retry.requestStop();
            assert(retry.wait(3000));
            assert(samples >= 3);
        }
        assert(active == 2 && failures == 1);
    }
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    std::cout << "Microphone packing, Opus, timestamps, discard, capture and teardown passed: "
              << stoppedCount << " frames / " << elapsed << " ms (" << (privatePulse ? "private Pulse" : "SDL dummy") << ")\n";
}
