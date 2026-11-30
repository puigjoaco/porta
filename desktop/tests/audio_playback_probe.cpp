// Run only through audio_playback_pipewire.py, never on the desktop session.
// Build out of tree with qmake6 tests/audio_playback_test.pro && make.
// Monitor timestamps use Pulse capture timing. This measures decoded-packet
// submission to a virtual sink, not network transit, DAC latency, or lip sync.
#include "sdl.h"
#include <pulse/pulseaudio.h>
#include <QJsonDocument>
#include <cassert>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

extern "C" int LiGetPendingAudioDuration() { return 0; }
using Clock = std::chrono::steady_clock;
static double nowMs() { return std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count(); }
struct Capture {
    pa_threaded_mainloop* loop;
    pa_stream* stream = nullptr;
    std::map<int, double> detected;
    int lastId = 0;
    uint64_t silentFrames = 0;
    std::vector<double> gaps;
    static void read(pa_stream* stream, size_t, void* opaque) {
        auto& self = *static_cast<Capture*>(opaque);
        const void* bytes;
        size_t size;
        if (pa_stream_peek(stream, &bytes, &size) < 0 || !size) return;
        pa_usec_t latency = 0;
        int negative = 0;
        const bool valid = pa_stream_get_latency(stream, &latency, &negative) == 0;
        const double firstMs = nowMs() - (negative ? -1 : 1) * double(latency) / 1000;
        if (bytes && valid) {
            const auto* samples = static_cast<const float*>(bytes);
            for (size_t f = 0; f < size / sizeof(float); f += 2) {
                if (samples[f] == 0 && self.lastId >= 100) ++self.silentFrames;
                else if (self.silentFrames) {
                    if (self.silentFrames >= 48) self.gaps.push_back(double(self.silentFrames) / 48);
                    self.silentFrames = 0;
                }
            }
            for (size_t i = 0; i + 15 < size / sizeof(float); i += 2) {
                const int id = int(std::round((samples[i] - 0.1f) * 100000));
                if (id < 1 || id > 42000 || std::abs(samples[i] - (0.1f + id / 100000.0f)) > 0.0000005f) continue;
                // Reject ramps/fades by requiring eight consecutive constant frames.
                bool same = true;
                for (unsigned f = 1; f < 8; ++f) same &= samples[i + f * 2] == samples[i];
                if (same) {
                    self.lastId = id;
                    if (!self.detected.count(id)) self.detected[id] = firstMs + double(i / 2) / 48;
                }
            }
        }
        pa_stream_drop(stream);
    }
};

int main(int argc, char** argv)
{
    assert(argc == 2);
    const auto root = qgetenv("PORTA_AUDIO_PRIVATE_ROOT");
    assert(root.startsWith('/') && qgetenv("PULSE_SERVER").startsWith("unix:" + root + '/'));
    const bool jitter = std::string(argv[1]) == "jitter";
    Capture capture;
    capture.loop = pa_threaded_mainloop_new();
    auto* context = pa_context_new(pa_threaded_mainloop_get_api(capture.loop), "Porta isolated probe");
    assert(pa_context_connect(context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) == 0);
    pa_threaded_mainloop_start(capture.loop);
    pa_threaded_mainloop_lock(capture.loop);
    for (unsigned i = 0; pa_context_get_state(context) != PA_CONTEXT_READY && i < 500; ++i) {
        pa_threaded_mainloop_unlock(capture.loop); SDL_Delay(2); pa_threaded_mainloop_lock(capture.loop);
    }
    assert(pa_context_get_state(context) == PA_CONTEXT_READY);
    const pa_sample_spec spec { PA_SAMPLE_FLOAT32NE, 48000, 2 };
    capture.stream = pa_stream_new(context, "Porta monitor probe", &spec, nullptr);
    pa_stream_set_read_callback(capture.stream, Capture::read, &capture);
    pa_buffer_attr attr;
    memset(&attr, 0xff, sizeof(attr));
    attr.fragsize = 240 * 2 * sizeof(float);
    assert(pa_stream_connect_record(capture.stream, "porta_playback.monitor", &attr,
        pa_stream_flags_t(PA_STREAM_ADJUST_LATENCY | PA_STREAM_AUTO_TIMING_UPDATE | PA_STREAM_INTERPOLATE_TIMING)) == 0);
    pa_threaded_mainloop_unlock(capture.loop);
    SDL_Delay(1500);
    QJsonObject summary;
    std::map<int, double> arrivals;
    {
        SdlAudioRenderer renderer;
        OPUS_MULTISTREAM_CONFIGURATION config {};
        config.sampleRate = 48000; config.channelCount = 2; config.samplesPerFrame = 240;
        assert(renderer.prepareForPlayback(&config));
        const auto start = Clock::now();
        const int packets = jitter ? 40500 : 1600;
        for (int id = 1; id <= packets; ++id) {
            auto deadline = start + std::chrono::milliseconds((id - 1) * 5);
            // Bounded bursts: 18 ms early, then 25 ms and 35 ms late. Delayed
            // packets are released together, matching a real network burst.
            if (jitter) {
                int delay = 0;
                if (id >= 400 && id < 1400) {
                    const int phase = (id - 400) % 100;
                    if (phase < 20) delay = id < 700 ? 18 : id < 1000 ? 25 : 35;
                }
                deadline += std::chrono::milliseconds(delay);
            }
            std::this_thread::sleep_until(deadline);
            arrivals[id] = nowMs();
            std::fill_n(static_cast<float*>(renderer.getAudioBuffer(nullptr)), 480, 0.1f + id / 100000.0f);
            assert(renderer.submitAudio(480 * sizeof(float)));
        }
#ifndef PORTA_BASELINE
        summary = renderer.latencySummary();
#endif
        SDL_Delay(200);
    }
    pa_threaded_mainloop_lock(capture.loop);
    std::vector<double> steady, stressed, recovery;
    for (const auto& sample : capture.detected) {
        if (!arrivals.count(sample.first)) continue;
        const double latency = sample.second - arrivals[sample.first];
        if (sample.first >= 100 && sample.first < 350) steady.push_back(latency);
        if (sample.first >= 400 && sample.first < 1500) stressed.push_back(latency);
        if (sample.first >= 40000 || (!jitter && sample.first >= 1400)) recovery.push_back(latency);
    }
    auto stats = [](std::vector<double> values) {
        std::sort(values.begin(), values.end());
        QJsonObject result {{"samples", int(values.size())}};
        if (!values.empty()) {
            result.insert("p50_ms", values[values.size() / 2]);
            result.insert("p95_ms", values[size_t((values.size() - 1) * 0.95)]);
            result.insert("min_ms", values.front()); result.insert("max_ms", values.back());
        }
        return result;
    };
    summary.insert("arrival_to_monitor_steady", stats(steady));
    summary.insert("arrival_to_monitor_jitter", stats(stressed));
    summary.insert("arrival_to_monitor_recovered", stats(recovery));
    summary.insert("detected_packets", int(capture.detected.size()));
    summary.insert("sent_packets", int(arrivals.size()));
    summary.insert("monitor_silence_events", int(capture.gaps.size()));
    double gapMs = 0;
    for (auto gap : capture.gaps) gapMs += gap;
    summary.insert("monitor_silence_ms", gapMs);
    pa_stream_disconnect(capture.stream); pa_stream_unref(capture.stream);
    pa_context_disconnect(context); pa_context_unref(context);
    pa_threaded_mainloop_unlock(capture.loop);
    pa_threaded_mainloop_stop(capture.loop); pa_threaded_mainloop_free(capture.loop);
    std::cout << QJsonDocument(summary).toJson().constData();
}
