#pragma once

#include <functional>
#include <memory>

// Unknown observations must never invent a mute warning. Disabling capture
// resets deduplication so a restarted, already-muted stream warns again.
class MicrophoneMuteState
{
public:
    enum Change { None, Muted, Unmuted };
    Change update(bool enabled, bool known, bool muted)
    {
        const bool warning = enabled && known && muted;
        const bool changed = warning != m_Warning;
        m_Warning = warning;
        return changed ? (warning ? Muted : Unmuted) : None;
    }
private:
    bool m_Warning = false;
};

// Read-only Pulse introspection on its own mainloop thread. Also works with
// pipewire-pulse. No audio or device controls are changed by this monitor.
class MicrophoneMuteMonitor
{
public:
    explicit MicrophoneMuteMonitor(std::function<void(bool)> changed);
    ~MicrophoneMuteMonitor();
    void start();
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};
