#pragma once

#include "camerapacketizer.h"
#include <QThread>
#include <atomic>
#include <QMutex>
#include <QWaitCondition>

class CameraCapture : public QThread
{
public:
    explicit CameraCapture(CameraPacketizer::Sender send, std::function<bool()> keyframeRequested = {});
    ~CameraCapture() override;
    void requestStop()
    {
        QMutexLocker guard(&m_RetryMutex);
        m_Stopping.store(true);
        m_RetryWake.wakeAll();
    }
    void stop();
    void begin(const QString& device);
    std::function<void(bool)> stateChanged; // true only after a frame was sent; false on failure
protected:
    void run() override;
private:
    CameraPacketizer::Sender m_Send;
    std::function<bool()> m_KeyframeRequested; // Host resumed a paused camera.
    QString m_Device;
    std::atomic<bool> m_Stopping{false};
    QMutex m_RetryMutex;
    QWaitCondition m_RetryWake;
    uint32_t m_Sequence = 0; // Worker-only; runs never overlap.
};
