// Controlled by microphone_pipewire_smoke.py; never run on the user's server.
// Build like microphone_test.cpp, substituting this file as the test source.
#include "../app/streaming/audio/microphone.h"
#include <QCoreApplication>
#include <SDL.h>
#include <cassert>
#include <iostream>
#include <mutex>
#include <string>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const auto root = qgetenv("PORTA_MIC_PRIVATE_ROOT");
    assert(root.startsWith('/') && qgetenv("PULSE_SERVER").startsWith("unix:" + root + '/'));
    const bool nativePipeWire = argc == 2 && std::string(argv[1]) == "--native-pipewire";
    assert(qgetenv("PIPEWIRE_RUNTIME_DIR").startsWith(root + '/'));
    qputenv("SDL_AUDIODRIVER", nativePipeWire ? "pipewire" : "pulseaudio");
    std::mutex output;
    auto notify = [&](const char* message) {
        std::lock_guard<std::mutex> lock(output);
        std::cout << message << std::endl;
    };
    bool haveSequence = false;
    uint32_t previousSequence = 0;
    uint64_t previousTimestamp = 0;
    MicrophoneCapture capture([&](const unsigned char* packet, int length, uint32_t sequence, uint64_t timestamp) {
        assert(!haveSequence || (sequence == previousSequence + 1 && timestamp >= previousTimestamp));
        haveSequence = true; previousSequence = sequence; previousTimestamp = timestamp;
        if (length) assert(opus_packet_get_nb_samples(packet, length, 48000) == 240);
        return 0;
    });
    capture.setProtocolVersion(2);
    capture.stateChanged = [&](bool active) { assert(active); notify("ACTIVE"); };
    capture.muteChanged = [&](bool muted) { notify(muted ? "MUTED" : "UNMUTED"); };
    capture.begin();
    for (std::string command; std::getline(std::cin, command);) {
        if (command == "stop") {
            capture.requestStop();
            assert(capture.wait(3000));
            notify("STOPPED");
        }
        else if (command == "start") { assert(!capture.isRunning()); capture.begin(); }
        else { assert(command == "quit"); break; }
    }
    capture.requestStop();
    assert(capture.wait(3000));
}
