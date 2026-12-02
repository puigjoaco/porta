#pragma once

#include <linux/input.h>

// Classify single-finger movement at frame boundaries. Pressure, contact edges,
// multi-finger scrolling/gestures and damaged frames are not pointer motion.
// Coordinates remain in this reader and are never published or logged.
class TouchpadMotion {
public:
    bool event(unsigned type, unsigned code, int value) {
        if (type == EV_SYN && code == SYN_DROPPED) {
            m_Dropped = true;
            m_Baseline = false;
        }
        if (type == EV_KEY && code == BTN_TOUCH) {
            m_Touch = value != 0;
            m_Baseline = false;
            if (!m_Touch) m_Dropped = false;
        }
        if (m_Dropped) return false;
        if (type == EV_KEY && code == BTN_TOOL_FINGER) m_OneFinger = value != 0;
        if (type == EV_ABS && code == ABS_X) { m_X = value; m_Position = true; }
        if (type == EV_ABS && code == ABS_Y) { m_Y = value; m_Position = true; }
        if (type != EV_SYN || code != SYN_REPORT) return false;
        const bool motion = m_Touch && m_OneFinger && m_Baseline && m_Position &&
                (m_X != m_LastX || m_Y != m_LastY);
        m_Baseline = m_Touch && m_OneFinger;
        m_LastX = m_X; m_LastY = m_Y; m_Position = false;
        return motion;
    }
private:
    bool m_Touch = false, m_OneFinger = false, m_Dropped = false;
    bool m_Baseline = false, m_Position = false;
    int m_X = 0, m_Y = 0, m_LastX = 0, m_LastY = 0;
};
