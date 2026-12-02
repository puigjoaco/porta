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
    uint32_t lastActivity = 0; // Raw single-finger touchpad motion only.
    uint32_t motionSince = 0;
    uint32_t lastMouseReceived = 0;
    uint32_t lastTyping = 0;
    // Recent typing bursts (first/last key), newest at burstHead.
    static constexpr unsigned kBursts = 16;
    uint32_t burstStart[kBursts] = {};
    uint32_t burstEnd[kBursts] = {};
    unsigned burstCount = 0;
    unsigned burstHead = 0;
    uint32_t contactStart = 0;
    unsigned typingKeysHeld = 0;
    bool typingSeen = false;
    bool typingContact = false;
    bool contactSeen = false;
    bool backendResetPending = false;
    uint32_t backendResetAt = 0;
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
        backendResetPending = false;
        contactSeen = false;
        typingContact = false;
        lastMouseReceived = now;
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
    void keyboard(uint32_t now, unsigned held, bool pressed) {
        typingKeysHeld = held;
        if (!pressed) return;
        if (!typingSeen || now - lastTyping > 1000) {
            burstHead = (burstHead + 1) % kBursts;
            burstStart[burstHead] = now;
            burstCount = std::min(burstCount + 1, kBursts);
        }
        burstEnd[burstHead] = now;
        lastTyping = now;
        typingSeen = true;
    }
    void activity(uint32_t now, uint32_t contact = 0) {
        if (!activitySeen || now - lastActivity > 2000) motionSince = now;
        lastActivity = now;
        activitySeen = true;
        if (!contactSeen || contactStart != contact) {
            contactStart = contact;
            contactSeen = true;
            // A contact that begins while typing can stay suppressed until it
            // lifts. This is evidence of possible DWT, not proof of KWin state.
            typingContact = typingKeysHeld || startedWhileTyping(contact);
        }
    }
    // The contact began inside a recent typing burst or within 1 s after it.
    // Bursts are kept so later keystrokes cannot hide that overlap. Unsigned
    // interval checks stay correct across clock wraparound.
    bool startedWhileTyping(uint32_t contact) const {
        for (unsigned i = 0; i < burstCount; ++i) {
            const unsigned b = (burstHead + kBursts - i) % kBursts;
            if (contact - burstStart[b] <= burstEnd[b] + 1000 - burstStart[b]) return true;
        }
        return false;
    }
    void mouseReceived(uint32_t now) {
        lastMouseReceived = now;
        motionSince = now;
        activitySeen = false;
        stallRecovered = false;
        typingContact = false; // SDL delivery proves this contact was admitted.
    }
    bool missingPointer(uint32_t now, bool focused) const {
        return intended && focused && activitySeen && now - lastActivity <= 2000 &&
                now - motionSince >= 5000 && now - lastMouseReceived >= 5000;
    }
    bool typingSuppressed(uint32_t now) const {
        return typingContact || typingKeysHeld || (typingSeen && now - lastTyping <= 1000);
    }
    bool stalled(uint32_t now, bool focused) const {
        return missingPointer(now, focused) && !typingSuppressed(now);
    }
    bool recoverStall(uint32_t now, bool focused) {
        // One attempt per missing-pointer episode; SDL motion, not successful
        // setter calls or synthetic synchronization, confirms recovery.
        if (!stalled(now, focused) || stallRecovered) return false;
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
