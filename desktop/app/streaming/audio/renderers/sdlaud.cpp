#include "sdl.h"

#include <Limelight.h>
#include <string>

#ifdef HAVE_PULSE_MICROPHONE
#include <pulse/pulseaudio.h>
#include <unistd.h>

namespace {
// Read-only, bounded snapshot of this process's sole playback stream. Unknown
// backends/ambiguous streams remain null rather than reporting a guessed quantum.
QJsonObject pulseLatency()
{
    struct Snapshot {
        unsigned matches = 0;
        pa_usec_t stream = 0, sink = 0;
        uint32_t rate = 0;
    } snapshot;
    auto* loop = pa_mainloop_new();
    if (!loop) return {};
    auto* context = pa_context_new(pa_mainloop_get_api(loop), "Porta playback latency");
    if (!context) { pa_mainloop_free(loop); return {}; }
    pa_operation* operation = nullptr;
    const auto deadline = SDL_GetTicks() + 100;
    if (pa_context_connect(context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) >= 0) {
        while (!SDL_TICKS_PASSED(SDL_GetTicks(), deadline)) {
            pa_mainloop_iterate(loop, 0, nullptr);
            const auto state = pa_context_get_state(context);
            if (!PA_CONTEXT_IS_GOOD(state)) break;
            if (state == PA_CONTEXT_READY && !operation) {
                operation = pa_context_get_sink_input_info_list(context,
                    [](pa_context*, const pa_sink_input_info* info, int, void* data) {
                        if (!info) return;
                        const char* pid = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_PROCESS_ID);
                        if (pid && std::to_string(getpid()) == pid) {
                            auto& result = *static_cast<Snapshot*>(data);
                            ++result.matches;
                            result.stream = info->buffer_usec;
                            result.sink = info->sink_usec;
                            result.rate = info->sample_spec.rate;
                        }
                    }, &snapshot);
                if (!operation) break;
            }
            if (operation && pa_operation_get_state(operation) != PA_OPERATION_RUNNING) break;
            SDL_Delay(1);
        }
    }
    const bool complete = operation && pa_operation_get_state(operation) == PA_OPERATION_DONE;
    if (operation) { pa_operation_cancel(operation); pa_operation_unref(operation); }
    pa_context_disconnect(context);
    pa_context_unref(context);
    pa_mainloop_free(loop);
    if (!complete || snapshot.matches != 1) return {};
    return {{"server_stream_ms", double(snapshot.stream) / 1000},
            {"server_sink_ms", double(snapshot.sink) / 1000},
            {"server_sample_rate", int(snapshot.rate)}};
}
}
#endif

SdlAudioRenderer::SdlAudioRenderer()
    : m_AudioDevice(0), m_AudioBuffer(nullptr)
{
    // The microphone may hold its own SDL audio subsystem reference.
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_AUDIO) failed: %s", SDL_GetError());
        SDL_assert(SDL_WasInit(SDL_INIT_AUDIO));
    }
}

bool SdlAudioRenderer::prepareForPlayback(const OPUS_MULTISTREAM_CONFIGURATION* opusConfig)
{
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = opusConfig->sampleRate;
    want.format = AUDIO_F32SYS;
    want.channels = opusConfig->channelCount;
    // Two packets at 5 ms. Slow connections retain two of their larger packets.
    // SDL passes this stream-local request to native PipeWire as node.latency.
    want.samples = SDL_max(opusConfig->sampleRate / 100, opusConfig->samplesPerFrame * 2);
    want.callback = audioCallback;
    want.userdata = this;
    m_SampleRate = want.freq;
    m_Channels = want.channels;
    m_FrameSize = opusConfig->samplesPerFrame * want.channels * sizeof(float);

    m_AudioDevice = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!m_AudioDevice) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to open audio device: %s", SDL_GetError());
        return false;
    }
    m_DeviceFrames = have.samples;
    m_Playback.configure(have.freq, have.channels, opusConfig->samplesPerFrame, have.samples);
    m_AudioBuffer = SDL_malloc(m_FrameSize);
    if (!m_AudioBuffer) return false;

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Playback device: %s, requested %u samples, obtained %u (%.2f ms); adaptive queue %.2f ms",
                SDL_GetCurrentAudioDriver(), want.samples, have.samples,
                double(have.samples) * 1000 / have.freq,
                double(m_Playback.target()) * 1000 / (m_SampleRate * m_Channels));
    SDL_PauseAudioDevice(m_AudioDevice, 0);
    return true;
}

SdlAudioRenderer::~SdlAudioRenderer()
{
    if (m_AudioDevice) {
        SDL_PauseAudioDevice(m_AudioDevice, 1);
        SDL_CloseAudioDevice(m_AudioDevice);
    }
    SDL_free(m_AudioBuffer);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void SdlAudioRenderer::audioCallback(void* context, Uint8* output, int bytes)
{
    auto& self = *static_cast<SdlAudioRenderer*>(context);
    self.m_Playback.render(reinterpret_cast<float*>(output), bytes / sizeof(float), SDL_GetPerformanceCounter() / (SDL_GetPerformanceFrequency() / 1000));
}

void* SdlAudioRenderer::getAudioBuffer(int*) { return m_AudioBuffer; }

void SdlAudioRenderer::setMuted(bool muted)
{
    SDL_LockAudioDevice(m_AudioDevice);
    m_Playback.setMuted(muted);
    SDL_UnlockAudioDevice(m_AudioDevice);
}

bool SdlAudioRenderer::submitAudio(int bytesWritten)
{
    if (bytesWritten <= 0) return true;
    for (unsigned i = 0; i < 100; ++i) {
        if (SDL_GetAudioDeviceStatus(m_AudioDevice) == SDL_AUDIO_STOPPED) return false;
        SDL_LockAudioDevice(m_AudioDevice);
        if (m_Playback.shouldDropTransport(LiGetPendingAudioDuration())) {
            ++m_TransportDrops;
            SDL_UnlockAudioDevice(m_AudioDevice);
            return true;
        }
        const unsigned count = unsigned(bytesWritten) / sizeof(float);
        const bool ready = m_Playback.canPush(count);
        const bool queued = ready && m_Playback.push(static_cast<float*>(m_AudioBuffer), count);
        SDL_UnlockAudioDevice(m_AudioDevice);
        if (ready) return queued;
        SDL_Delay(1);
    }
    // A stuck device cannot accumulate unbounded latency. Reinitialize it using
    // the existing renderer recovery and transport drop-window mechanism.
    return false;
}

QJsonObject SdlAudioRenderer::latencySummary()
{
    if (!m_AudioDevice) return {};
    SDL_LockAudioDevice(m_AudioDevice);
    const double msPerSample = 1000.0 / (m_SampleRate * m_Channels);
    QJsonObject result {
        {"driver", SDL_GetCurrentAudioDriver()},
        {"underrun_source", "PCM callback starvation (startup/rebuffer/muted silence excluded)"},
        {"server_latency_source", "Pulse sink-input snapshot; null when unavailable"},
        {"server_underruns", QJsonValue(QJsonValue::Null)},
        {"device_buffer_ms", double(m_DeviceFrames) * 1000 / m_SampleRate},
        {"queue_target_ms", m_Playback.target() * msPerSample},
        {"queue_target_max_ms", m_Playback.maxTarget() * msPerSample},
        {"queue_ms", m_Playback.queued() * msPerSample},
        {"recovery_catchup_ms", m_Playback.caughtUp() * msPerSample},
        {"queue_max_ms", m_Playback.maxQueued() * msPerSample},
        {"underruns", double(m_Playback.underruns())},
        {"underrun_missing_ms", m_Playback.missing() * msPerSample},
        {"rebuffer_silence_ms", m_Playback.recoverySilence() * msPerSample},
        {"played_ms", m_Playback.played() * msPerSample},
        {"transport_dropped_packets", int(m_TransportDrops)},
        {"server_stream_ms", QJsonValue(QJsonValue::Null)},
        {"server_sink_ms", QJsonValue(QJsonValue::Null)},
        {"graph_quantum_ms", QJsonValue(QJsonValue::Null)}
    };
    SDL_UnlockAudioDevice(m_AudioDevice);
#ifdef HAVE_PULSE_MICROPHONE
    if (qstrcmp(SDL_GetCurrentAudioDriver(), "pulseaudio") == 0) {
        const auto server = pulseLatency();
        for (auto i = server.begin(); i != server.end(); ++i) result.insert(i.key(), i.value());
    }
#endif
    return result;
}

IAudioRenderer::AudioFormat SdlAudioRenderer::getAudioBufferFormat() { return AudioFormat::Float32NE; }
