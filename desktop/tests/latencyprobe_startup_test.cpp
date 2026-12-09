// Standalone regression: a slow private host must not consume probe warmup.
// Links SDL2/libavutil; all input entry points are local fakes, never real input.
#include "../app/streaming/latencyprobe.h"

#include <atomic>
#include <fstream>
#include <string>
#include <unistd.h>

static std::atomic<unsigned> sentInputs{0};

extern "C" uint64_t LiGetMicroseconds(void)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

extern "C" int LiSendMousePositionEvent(short, short, short, short)
{
    ++sentInputs;
    return 0;
}

extern "C" int LiSendMouseButtonEvent(char, int)
{
    ++sentInputs;
    return 0;
}

extern "C" int LiSendKeyboardEvent2(short, char, char, char)
{
    ++sentInputs;
    return 0;
}

int main()
{
    char path[] = "/tmp/porta-probe-startup-XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) return 1;
    close(fd);
    setenv("PORTA_LATENCY_PROBE", path, 1);
    setenv("PORTA_LATENCY_PROBE_EVENTS", "1", 1);
    unsetenv("PORTA_LATENCY_PROBE_PASSIVE");
    auto& probe = LatencyProbe::Probe::instance();
    probe.start();
    bool failed = false;
    // Previously the fixed ten-second delay failed before the first marker.
    std::this_thread::sleep_for(std::chrono::seconds(11));
    failed |= sentInputs != 0;
    std::ifstream initial(path);
    std::string line;
    while (std::getline(initial, line)) failed |= line.find("no_marker") != std::string::npos;
    AVFrame frame{};
    probe.rendered(&frame, 0xc35a0000, 0, 0, 0, 0, 0);
    std::this_thread::sleep_for(std::chrono::seconds(2));
    failed |= sentInputs != 0; // warmup begins at actual video readiness
    std::this_thread::sleep_for(std::chrono::seconds(10));
    probe.stop();
    failed |= sentInputs == 0;
    unlink(path);
    if (failed) std::fprintf(stderr, "Delayed marker must precede warmup and input\n");
    return failed ? 1 : 0;
}
