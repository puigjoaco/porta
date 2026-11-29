#pragma once

// Independent of Qt/SDL so evdev sequences can be tested without a desktop.
class ThreeFingerSwipe
{
public:
    enum class Action { None, Minimize, Restore };

    ThreeFingerSwipe(int rangeX, int rangeY) : m_RangeX(rangeX), m_RangeY(rangeY) {}

    void fingers(bool three) { reset(); m_Active = three; }
    void reset() { m_Active = m_Fired = m_HaveX = m_HaveY = false; }
    void x(int value) {
        if (!m_Active) return;
        if (!m_HaveX) { m_StartX = value; m_HaveX = true; }
        m_X = value;
    }
    void y(int value) {
        if (!m_Active) return;
        if (!m_HaveY) { m_StartY = value; m_HaveY = true; }
        m_Y = value;
    }
    Action sync() {
        if (!m_Active || m_Fired || !m_HaveY || m_RangeX <= 0 || m_RangeY <= 0) return Action::None;
        const double dy = double(m_Y - m_StartY) / m_RangeY;
        const double dx = m_HaveX ? double(m_X - m_StartX) / m_RangeX : 0;
        const double ay = dy < 0 ? -dy : dy;
        const double ax = dx < 0 ? -dx : dx;
        if (ay <= 0.15 || ay <= 1.5 * ax) return Action::None;
        m_Fired = true;
        return dy < 0 ? Action::Restore : Action::Minimize;
    }
private:
    int m_RangeX, m_RangeY;
    int m_StartX = 0, m_StartY = 0, m_X = 0, m_Y = 0;
    bool m_Active = false, m_Fired = false, m_HaveX = false, m_HaveY = false;
};
