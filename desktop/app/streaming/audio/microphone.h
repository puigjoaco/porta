#pragma once

#include "microphoneencoder.h"
#include <QThread>
#include <atomic>

// Session-owned, Linux-only capture. stop() must precede LiStopConnection().
class MicrophoneCapture : public QThread
{
public:
    explicit MicrophoneCapture(MicrophoneEncoder::Sender send, std::function<bool()> resetRequested = {});
    ~MicrophoneCapture() override;
    void setProtocolVersion(unsigned version) { Q_ASSERT(!isRunning()); m_ProtocolVersion = version; }
    void requestStop() { m_Stopping.store(true); }
    void stop();
    void begin() { Q_ASSERT(!isRunning()); m_Stopping = false; start(); }
    std::function<void(bool)> stateChanged;
    std::function<void(bool)> muteChanged; // OS source mute; never changes it

protected:
    void run() override;

private:
    MicrophoneEncoder::Sender m_Send;
    std::function<bool()> m_ResetRequested; // Host resumed a paused microphone.
    std::atomic<bool> m_Stopping{false};
    // Worker-only; runs never overlap, so restarts continue the session's sequence.
    unsigned m_ProtocolVersion = 1;
    uint32_t m_Sequence = 0;
    uint64_t m_Timestamp = 0;
};
