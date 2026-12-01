#pragma once

#include <cstdint>
#include <algorithm>

// Times use SDL's unsigned millisecond clock (including wraparound). Only the
// SDL thread owns this state; evdev workers publish timestamps atomically.
struct CaptureRecovery {
    bool intended = false;
    bool retryPending = false;
    unsigned failures = 0;
    uint32_t nextRetry = 0;
    uint32_t lastActivity = 0;
    uint32_t lastMouseSent = 0;
    uint32_t lastStallRecovery = 0;
    bool activitySeen = false;
    bool stallRecovered = false;

    void setIntent(bool active, uint32_t now) {
        intended = active;
        retryPending = false;
        failures = 0;
        lastMouseSent = now;
        activitySeen = false;
        stallRecovered = false;
    }
    void failed(uint32_t now) {
        retryPending = true;
        nextRetry = now + std::min(250u << std::min(failures, 5u), 5000u);
        failures = std::min(failures + 1, 6u);
    }
    void succeeded() { retryPending = false; failures = 0; }
    bool retryDue(uint32_t now, bool focused) const {
        return intended && focused && retryPending && int32_t(now - nextRetry) >= 0;
    }
    void activity(uint32_t now) { lastActivity = now; activitySeen = true; }
    bool stalled(uint32_t now, bool focused) const {
        return intended && focused && activitySeen && now - lastActivity <= 2000 &&
                now - lastMouseSent >= 5000;
    }
    bool recoverStall(uint32_t now, bool focused) {
        if (!stalled(now, focused) || (stallRecovered && now - lastStallRecovery < 15000)) return false;
        lastStallRecovery = now;
        stallRecovered = true;
        return true;
    }
};

struct MouseSendFailures {
    bool logged = false;
    uint32_t lastLog = 0;
    bool shouldLog(int result, uint32_t now) {
        if (result == 0) return false;
        if (logged && now - lastLog < 5000) return false;
        logged = true;
        lastLog = now;
        return true;
    }
};
