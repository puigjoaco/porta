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
protected:
    void run() override;
private:
    CameraPacketizer::Sender m_Send;
    std::atomic<bool> m_Stopping{false};
};
