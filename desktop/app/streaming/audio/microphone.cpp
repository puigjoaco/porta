#include "microphone.h"
#include "microphonemute.h"
#include <SDL.h>
#include <utility>

MicrophoneCapture::MicrophoneCapture(MicrophoneEncoder::Sender send, std::function<bool()> resetRequested)
    : m_Send(std::move(send)), m_ResetRequested(std::move(resetRequested))
{
    setObjectName("Porta microphone");
}

MicrophoneCapture::~MicrophoneCapture()
{
    stop();
}

void MicrophoneCapture::stop()
{
    requestStop();
    wait();
}

void MicrophoneCapture::run()
{
    if (m_Stopping.load()) return;

    // Take our own SDL subsystem reference while sharing it with playback.
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "Microphone unavailable: audio capture initialization failed");
        if (stateChanged) stateChanged(false);
        return;
    }

    SDL_AudioSpec wanted = {}, obtained = {};
    wanted.freq = MicrophoneEncoder::SampleRate;
    wanted.format = AUDIO_S16SYS;
    wanted.channels = 1;
    wanted.samples = m_ProtocolVersion == 2 ? 240 : 480;
    // SDL converts the default input to our exact format if the backend needs it.
    SDL_AudioDeviceID device = m_Stopping.load() ? 0 :
                SDL_OpenAudioDevice(nullptr, SDL_TRUE, &wanted, &obtained, 0);
    bool failed = device == 0;
    if (device) {
        MicrophoneEncoder encoder(m_Sequence, m_Timestamp, m_ProtocolVersion);
        encoder.setResetRequest(m_ResetRequested);
        failed = !encoder.isValid();
        if (!failed && !m_Stopping.load()) {
            SDL_PauseAudioDevice(device, 0);
            MicrophoneMuteMonitor muteMonitor([this](bool muted) {
                if (!m_Stopping.load() && muteChanged) muteChanged(muted);
            });
            const char* driver = SDL_GetCurrentAudioDriver();
            const bool monitorMute = driver && (!SDL_strcmp(driver, "pulseaudio") || !SDL_strcmp(driver, "pipewire"));
            bool reportedActive = false;
            std::array<opus_int16, MicrophoneEncoder::FrameSamples> pcm;
            while (!m_Stopping.load()) {
                if (SDL_GetAudioDeviceStatus(device) == SDL_AUDIO_STOPPED) {
                    failed = true;
                    break;
                }
                Uint32 queued = SDL_GetQueuedAudioSize(device);
                if (queued > sizeof(pcm) * 6) {
                    // Never forward a burst of stale dictation after a long stall.
                    SDL_ClearQueuedAudio(device);
                    encoder.discard(queued / sizeof(opus_int16));
                }
                else {
                    Uint32 bytes = SDL_DequeueAudio(device, pcm.data(), sizeof(pcm));
                    if (bytes && !encoder.push(pcm.data(), bytes / sizeof(opus_int16),
                            [this](const unsigned char* packet, int length, uint32_t sequence, uint64_t timestamp) {
                                return m_Stopping.load() ? -1 : m_Send(packet, length, sequence, timestamp);
                            })) {
                        failed = true;
                        break;
                    }
                }
                if (!reportedActive && !failed && encoder.isValid()) {
                    reportedActive = true;
                    if (stateChanged) stateChanged(true);
                    if (monitorMute) muteMonitor.start();
                }
                msleep(2);
            }
        }
        SDL_CloseAudioDevice(device);
        encoder.stop(m_Send); // Release the host source even if capture failed mid-session.
        m_Sequence = encoder.sequence();
        m_Timestamp = encoder.timestamp();
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    if (failed && !m_Stopping.load()) {
        if (stateChanged) stateChanged(false);
        // No samples, device names, or audio content are logged or saved.
        SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "Microphone unavailable: capture, encoding or transport failed; continuing stream");
    }
}
