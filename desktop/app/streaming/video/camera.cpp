#include "camera.h"
#include "cameraencoder.h"
#include "camerapipewire.h"
#include <utility>
#include <SDL.h>

CameraCapture::CameraCapture(CameraPacketizer::Sender send) : m_Send(std::move(send))
{
    setObjectName("Porta camera");
}

CameraCapture::~CameraCapture() { stop(); }
void CameraCapture::stop() { requestStop(); wait(); }

void CameraCapture::begin(const QString& device)
{
    Q_ASSERT(!isRunning());
    m_Device = device;
    m_Stopping = false;
    start();
}

void CameraCapture::run()
{
    if (m_Stopping.load()) return;
    CameraEncoder encoder;
    encoder.setSequence(m_Sequence);
    bool failed = !encoder.isValid();
    if (failed) SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Camera unavailable: encoder initialization failed; continuing stream");
#ifdef HAVE_PIPEWIRE_CAMERA
    if (!failed && !m_Stopping.load()) {
        auto result = cameraCapturePipeWire(encoder, m_Stopping, m_Send, m_Device, [this](int, int) {
            if (stateChanged) stateChanged(true);
        });
        failed = result != CameraPipeWireResult::Stopped;
    }
#else
    // Capture without the portal would bypass the user's permission decision.
    failed = true;
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Camera unavailable: portal capture support was not built; continuing stream");
#endif
    bool stopFailed = false;
    encoder.stop([&](const unsigned char* packet, int length) {
        int result = m_Send(packet, length);
        stopFailed = result != 0;
        return result;
    });
    if (stopFailed) SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Camera unavailable: transport stop send failed; continuing stream");
    m_Sequence = encoder.sequence();
    if (failed && !m_Stopping.load() && stateChanged) stateChanged(false);
}
