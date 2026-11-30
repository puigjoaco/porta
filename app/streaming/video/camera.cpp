#include "camera.h"
#include "cameraencoder.h"
#include "camerapipewire.h"
#include <utility>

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
#endif
    encoder.stop(m_Send);
    m_Sequence = encoder.sequence();
    if (failed && !m_Stopping.load() && stateChanged) stateChanged(false);
}
