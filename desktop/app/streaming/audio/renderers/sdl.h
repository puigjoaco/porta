#pragma once

#include "renderer.h"
#include "SDL_compat.h"
#include "playbackbuffer.h"

class SdlAudioRenderer : public IAudioRenderer
{
public:
    SdlAudioRenderer();

    virtual ~SdlAudioRenderer();

    virtual bool prepareForPlayback(const OPUS_MULTISTREAM_CONFIGURATION* opusConfig);

    virtual void* getAudioBuffer(int* size);

    virtual bool submitAudio(int bytesWritten);

    virtual AudioFormat getAudioBufferFormat();

    QJsonObject latencySummary() override;

    void setMuted(bool muted) override;

private:
    static void audioCallback(void* context, Uint8* output, int bytes);
    SDL_AudioDeviceID m_AudioDevice;
    void* m_AudioBuffer;
    Uint32 m_FrameSize;
    Uint32 m_SampleRate = 0, m_Channels = 0, m_DeviceFrames = 0;
    Uint32 m_TransportDrops = 0;
    PlaybackBuffer m_Playback;
};
