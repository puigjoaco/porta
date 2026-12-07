#include "camera.h"
#include "cameraencoder.h"
#include "camerapipewire.h"
#include <utility>
#include <optional>
#include <QFileInfo>
#include <SDL.h>
#ifdef Q_OS_LINUX
#include <sys/inotify.h>
#include <unistd.h>
#endif

CameraCapture::CameraCapture(CameraPacketizer::Sender send, std::function<bool()> keyframeRequested,
                             std::function<bool()> demanded, QString systemBlockPath)
    : m_Send(std::move(send)), m_KeyframeRequested(std::move(keyframeRequested)),
      m_Demanded(std::move(demanded)), m_SystemBlockPath(std::move(systemBlockPath))
{
    setObjectName("Porta camera");
}

CameraCapture::~CameraCapture() { stop(); }
void CameraCapture::stop() { requestStop(); wait(); }
bool CameraCapture::systemBlocked() const { return QFileInfo::exists(m_SystemBlockPath); }

void CameraCapture::begin(const QString& device, bool blocked)
{
    Q_ASSERT(!isRunning());
    m_Device = device;
    m_Stopping = false;
    m_UserBlocked = blocked;
    start();
}

void CameraCapture::run()
{
    if (m_Stopping.load()) return;
    // Watch the directory, not the file: Fn+F11 creates/deletes it. Install the
    // watch before the initial read so a transition cannot fall in the gap.
    int watch = -1;
#ifdef Q_OS_LINUX
    watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (watch >= 0 && inotify_add_watch(watch, QFileInfo(m_SystemBlockPath).absolutePath().toUtf8().constData(),
        IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF) < 0) {
        close(watch); watch = -1;
    }
#endif
    bool systemBlocked = QFileInfo::exists(m_SystemBlockPath);
    std::optional<Status> previous;
    auto status = [&](Status value) {
        if (previous == value) return;
        previous = value;
        const char* text = value == Status::SystemBlocked ? "Cámara apagada (Fn+F11)" :
            value == Status::Unavailable ? "Cámara apagada" : value == Status::UserBlocked ? "Camera blocked by user" :
            value == Status::Paused ? "Camera paused (no host demand)" :
            value == Status::Starting ? "Camera starting (host demand)" : "Camera active";
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "%s", text);
        if (statusChanged) statusChanged(value);
        if (value == Status::Active && stateChanged) stateChanged(true);
        if (value == Status::Unavailable && stateChanged) stateChanged(false);
    };
    auto cancelled = [&] {
#ifdef Q_OS_LINUX
        char events[4096];
        bool changed = watch < 0;
        if (watch >= 0) while (read(watch, events, sizeof(events)) > 0) changed = true;
        if (changed) systemBlocked = QFileInfo::exists(m_SystemBlockPath);
#endif
        if (m_Stopping.load()) return true;
        // Fn+F11 is only worth reporting when a host app is asking for the camera.
        if (systemBlocked) { status(m_Demanded && !m_Demanded() ? Status::Paused : Status::SystemBlocked); return true; }
        if (m_UserBlocked.load()) { status(Status::UserBlocked); return true; }
        if (m_Demanded && !m_Demanded()) { status(Status::Paused); return true; }
        return false;
    };
    bool terminal = false;
    while (!m_Stopping.load()) {
        if (cancelled()) {
            terminal = false; // A subsequent unblock/resume gets a fresh attempt.
            QMutexLocker guard(&m_RetryMutex);
            if (!m_Stopping.load()) m_RetryWake.wait(&m_RetryMutex, 50);
            continue;
        }
        if (terminal) {
            QMutexLocker guard(&m_RetryMutex);
            if (!m_Stopping.load()) m_RetryWake.wait(&m_RetryMutex, 50);
            continue;
        }
        if (previous != Status::Unavailable) status(Status::Starting);
        // A new encoder/stream for every resume, with a retained wire sequence.
        // Its first frame is an IDR, including after a producer recovery.
        CameraEncoder encoder;
        encoder.setSequence(m_Sequence);
        CameraPipeWireResult result = CameraPipeWireResult::Failed;
#ifdef HAVE_PIPEWIRE_CAMERA
        if (encoder.isValid())
            result = cameraCapturePipeWire(encoder, m_Stopping, m_Send, m_Device,
                [&](int, int) { status(Status::Active); }, false, m_KeyframeRequested,
                cancelled, [&] { status(Status::Unavailable); }, true);
#endif
        // capturePipeWire has destroyed its stream and all links before STOP.
        encoder.stop(m_Send);
        m_Sequence = encoder.sequence();
        if (cancelled()) continue;
        if (result == CameraPipeWireResult::Failed) {
            status(Status::Unavailable);
            terminal = true; // Permission denial/transport failure: never retry it.
        }
        // Retryable attempts already waited for a registry change or >=30 s
        // without a stream. Keep the unavailable state across failed retries.
    }
#ifdef Q_OS_LINUX
    if (watch >= 0) close(watch);
#endif
}
