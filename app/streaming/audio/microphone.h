#pragma once

#include "microphoneencoder.h"
#include <QThread>
#include <atomic>

// Session-owned, Linux-only capture. stop() must precede LiStopConnection().
class MicrophoneCapture : public QThread
{
public:
    explicit MicrophoneCapture(MicrophoneEncoder::Sender send);
    ~MicrophoneCapture() override;
    void requestStop() { m_Stopping.store(true); }
    void stop();

protected:
    void run() override;

private:
    MicrophoneEncoder::Sender m_Send;
    std::atomic<bool> m_Stopping{false};
};
