#pragma once

#include <QThread>

#include <atomic>

// Lives on the stack inside Session::exec(). No input device is opened before
// streaming, and destruction stops and joins the reader before session cleanup.
class DesktopGestures : public QThread
{
public:
    // SDL user event code pushed after a gesture was applied;
    // data1 is 1 for minimize and 0 for restore.
    static constexpr int kGestureAppliedEventCode = 120;

    ~DesktopGestures() override;

    // True once a readable touchpad and KWin scripting were found.
    bool available() const { return m_Available; }

private:
    void run() override;

    std::atomic<bool> m_Available { false };
};
