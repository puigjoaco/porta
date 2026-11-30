#pragma once

#include "camerapacketizer.h"
#include <QThread>
#include <atomic>

class CameraCapture : public QThread
{
public:
    explicit CameraCapture(CameraPacketizer::Sender send);
    ~CameraCapture() override;
    void requestStop() { m_Stopping.store(true); }
    void stop();
    void begin(const QString& device);
    std::function<void(bool)> stateChanged; // true only after a frame was sent; false on failure
protected:
    void run() override;
private:
    CameraPacketizer::Sender m_Send;
    QString m_Device;
    std::atomic<bool> m_Stopping{false};
    uint32_t m_Sequence = 0; // Worker-only; runs never overlap.
};
