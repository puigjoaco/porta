#pragma once

#include "camerapacketizer.h"
#include <QThread>
#include <atomic>
#include <QMutex>
#include <QWaitCondition>

class CameraCapture : public QThread
{
public:
    enum class Status { Paused, Starting, Active, Unavailable, SystemBlocked, UserBlocked };
    explicit CameraCapture(CameraPacketizer::Sender send, std::function<bool()> keyframeRequested = {},
                           std::function<bool()> demanded = {},
                           QString systemBlockPath = QStringLiteral("/run/galaxybook-camera-blocked"));
    ~CameraCapture() override;
    void requestStop()
    {
        QMutexLocker guard(&m_RetryMutex);
        m_Stopping.store(true);
        m_RetryWake.wakeAll();
    }
    void setBlocked(bool blocked)
    {
        QMutexLocker guard(&m_RetryMutex);
        m_UserBlocked.store(blocked);
        m_RetryWake.wakeAll();
    }
    bool systemBlocked() const;
    void stop();
    void begin(const QString& device, bool blocked = false);
    std::function<void(bool)> stateChanged; // Legacy test/consumer notification.
    std::function<void(Status)> statusChanged; // Deduplicated policy/capture state.
protected:
    void run() override;
private:
    CameraPacketizer::Sender m_Send;
    std::function<bool()> m_KeyframeRequested, m_Demanded;
    QString m_Device, m_SystemBlockPath;
    std::atomic<bool> m_Stopping{false}, m_UserBlocked{false};
    QMutex m_RetryMutex;
    QWaitCondition m_RetryWake;
    uint32_t m_Sequence = 0; // Worker-only; runs never overlap.
};
