#pragma once

#include <QThread>

#include <atomic>
#include <cstdint>

// Session owns this worker. Deferred cleanup stops and joins it away from the
// GUI thread before another session can open a streaming window.
class DesktopGestures : public QThread
{
public:
    // SDL user event code pushed after a gesture was applied;
    // data1 is 1 for minimize and 0 for restore.
    static constexpr int kGestureAppliedEventCode = 120;

    ~DesktopGestures() override;

    // True once a readable touchpad and KWin scripting were found.
    bool available() const { return m_Available; }

    // One coherent snapshot: high word = raw motion time, low word = contact
    // start. No coordinates or key contents leave the evdev reader.
    uint64_t pointerActivity() const { return m_PointerActivity.load(std::memory_order_relaxed); }

private:
    void run() override;

    std::atomic<bool> m_Available { false };
    std::atomic<uint64_t> m_PointerActivity { 0 };
};
