#include "camera.h"
#include "cameraencoder.h"
#include "camerapipewire.h"
#include <utility>
#include <algorithm>
#include <SDL.h>

CameraCapture::CameraCapture(CameraPacketizer::Sender send, std::function<bool()> keyframeRequested)
    : m_Send(std::move(send)), m_KeyframeRequested(std::move(keyframeRequested))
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
    unsigned attempts = 0;
    while (!failed && !m_Stopping.load()) {
        auto result = cameraCapturePipeWire(encoder, m_Stopping, m_Send, m_Device, [this, &attempts](int, int) {
            attempts = 0;
            if (stateChanged) stateChanged(true);
        }, attempts == 0, m_KeyframeRequested);
        if (result != CameraPipeWireResult::Retryable && result != CameraPipeWireResult::NoCamera) {
            failed = result != CameraPipeWireResult::Stopped;
            break;
        }
        // capturePipeWire has destroyed the stream, remote and portal connection.
        // Give camera producers time to recover before negotiating a new stream.
        // This wait is cancellable, so off/session teardown never leaves capture
        // running or waits for a lengthy startup/recovery deadline.
        const unsigned delayMs = std::min(30000u, 500u << std::min(attempts++, 6u));
        if (attempts == 1)
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Camera waiting for device recovery");
        QMutexLocker guard(&m_RetryMutex);
        if (!m_Stopping.load()) m_RetryWake.wait(&m_RetryMutex, delayMs);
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
    // A terminated control channel cannot carry STOP. Session teardown has
    // already requested capture stop; that is not a new camera failure.
    if (stopFailed && !m_Stopping.load())
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Camera unavailable: transport stop send failed; continuing stream");
    m_Sequence = encoder.sequence();
    if (failed && !m_Stopping.load() && stateChanged) stateChanged(false);
}
