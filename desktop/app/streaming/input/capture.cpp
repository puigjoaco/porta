#include "input.h"

bool SdlInputHandler::captureWindowFocused() const
{
    if (!m_Window) return false;
    const Uint32 flags = SDL_GetWindowFlags(m_Window);
    return (flags & SDL_WINDOW_INPUT_FOCUS) && !(flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN));
}

void SdlInputHandler::recordSdlResult(const char* operation, int result)
{
    if (result >= 0) return;
    m_LastSdlResult = result;
    m_LastSdlError = QString::fromLatin1(operation) + ": " + QString::fromUtf8(SDL_GetError());
    if (m_CaptureRecovery.intended && captureWindowFocused()) {
        m_CaptureRecovery.failed(SDL_GetTicks());
    }
    logCaptureState(operation);
}

void SdlInputHandler::logCaptureState(const char* reason)
{
    int width = 0, height = 0;
    SDL_GetWindowSize(m_Window, &width, &height);
    const Uint32 flags = SDL_GetWindowFlags(m_Window);
    const Sint32 retryRemaining = Sint32(m_CaptureRecovery.nextRetry - SDL_GetTicks());
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Porta input reason=%s intended=%d actual=%d mode=%s fake=%d relative=%d "
                "keyboardFocus=%d mouseFocus=%d fullscreen=%d minimized=%d size=%dx%d "
                "constraint=%d rect=%d,%d,%d,%d sdlResult=%d error=%s retryMs=%u",
                reason, m_CaptureRecovery.intended, isCaptureActive(),
                m_AbsoluteMouseMode ? "absolute" : "relative", m_FakeMouseCaptureActive,
                SDL_GetRelativeMouseMode(), SDL_GetKeyboardFocus() == m_Window,
                SDL_GetMouseFocus() == m_Window, !!(flags & SDL_WINDOW_FULLSCREEN),
                !!(flags & SDL_WINDOW_MINIMIZED), width, height, m_ConstraintRectEnabled,
                m_ConstraintRect.x, m_ConstraintRect.y, m_ConstraintRect.w, m_ConstraintRect.h,
                m_LastSdlResult, m_LastSdlError.toUtf8().constData(),
                m_CaptureRecovery.retryPending && retryRemaining > 0 ? Uint32(retryRemaining) : 0);
}

void SdlInputHandler::applyCaptureState(bool active)
{
    if (!active) {
        recordSdlResult("relative-off", SDL_SetRelativeMouseMode(SDL_FALSE));
        recordSdlResult("cursor-show", SDL_ShowCursor(SDL_ENABLE));
        m_FakeMouseCaptureActive = false;
        if (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_MOUSE_CAPTURE) {
            recordSdlResult("capture-off", SDL_CaptureMouse(SDL_FALSE));
        }
        return;
    }

    if (m_AbsoluteMouseMode) {
        recordSdlResult("relative-off", SDL_SetRelativeMouseMode(SDL_FALSE));
    }
    else {
        const int result = SDL_SetRelativeMouseMode(SDL_TRUE);
        recordSdlResult("relative-on", result);
        if (result >= 0 && !SDL_GetRelativeMouseMode()) {
            recordSdlResult("relative-observation", SDL_SetError("Relative mode not applied"));
        }
    }
    m_FakeMouseCaptureActive = false;
    if (m_AbsoluteMouseMode || !SDL_GetRelativeMouseMode()) {
        int visibility = m_MouseCursorCapturedVisibilityState;
        if (m_AbsoluteMouseMode) {
            int x, y;
            SDL_GetMouseState(&x, &y);
            if (SDL_GetMouseFocus() != m_Window || !isMouseInVideoRegion(x, y)) {
                visibility = SDL_ENABLE;
            }
        }
        const int result = SDL_ShowCursor(visibility);
        recordSdlResult("cursor-capture", result);
        m_FakeMouseCaptureActive = result >= 0;
    }
}

void SdlInputHandler::setCaptureActive(bool active)
{
    m_CaptureRecovery.setIntent(active, SDL_GetTicks());
    reconcileCapture(active ? "capture-requested" : "capture-released");
}

void SdlInputHandler::reconcileCapture(const char* reason, bool resetBackend)
{
    if (!m_Window) return;
    if (m_CaptureRecovery.backendResetPending && m_CaptureRecovery.intended && captureWindowFocused() &&
            Sint32(SDL_GetTicks() - m_CaptureRecovery.backendResetAt) < 0) {
        // A stall release is in progress: keep the surface unconstrained until
        // the scheduled re-apply so the compositor observes the release.
        logCaptureState(reason);
        return;
    }
    m_CaptureRecovery.backendResetPending = false;
    m_LastSdlResult = 0;
    m_LastSdlError.clear();
    const bool active = m_CaptureRecovery.intended && captureWindowFocused();
    if (!active) raiseAllMouseButtons();
    if (resetBackend && active) {
        // Ask SDL to recreate backend constraints/locks, even when its cached
        // relative-mode flag claims the old surface is still captured.
        applyCaptureState(false);
    }
    // Some fullscreen backends cannot release relative mode during focus-loss
    // transitions. Suspend forwarding via isCaptureActive(), retaining that
    // backend lock until focus returns or the user explicitly releases it.
    const bool preserveFullscreenLock = !active && m_CaptureRecovery.intended &&
            !m_AbsoluteMouseMode && (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN) &&
            !(SDL_GetWindowFlags(m_Window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN));
    if (!preserveFullscreenLock) applyCaptureState(active);
    updatePointerRegionLock();
    updateKeyboardGrabState();
    if (m_LastSdlResult >= 0) m_CaptureRecovery.succeeded();
    logCaptureState(reason);

    if (active && m_AbsoluteMouseMode && SDL_GetMouseFocus() == m_Window) {
        // Wayland has no global pointer coordinates. SDL's window-local state
        // is valid after ENTER, including with fractional desktop scaling.
        SDL_MouseMotionEvent motion = {};
        motion.type = SDL_MOUSEMOTION;
        motion.windowID = SDL_GetWindowID(m_Window);
        SDL_GetMouseState(&motion.x, &motion.y);
#ifdef Q_OS_DARWIN
        // macOS can retain an old window-local position during activation.
        int windowX, windowY;
        SDL_GetGlobalMouseState(&motion.x, &motion.y);
        SDL_GetWindowPosition(m_Window, &windowX, &windowY);
        motion.x -= windowX;
        motion.y -= windowY;
#endif
        if (isMouseInVideoRegion(motion.x, motion.y)) {
            m_SynchronizingMouse = true;
            handleMouseMotionEvent(&motion);
            m_SynchronizingMouse = false;
        }
    }
}

void SdlInputHandler::notifyWindowEvent(const SDL_WindowEvent& event)
{
    switch (event.event) {
    case SDL_WINDOWEVENT_ENTER: reconcileCapture("pointer-enter"); break;
    case SDL_WINDOWEVENT_LEAVE: notifyMouseLeave(); break;
    case SDL_WINDOWEVENT_FOCUS_GAINED: notifyFocusGained(); break;
    case SDL_WINDOWEVENT_FOCUS_LOST: notifyFocusLost(); break;
    case SDL_WINDOWEVENT_SIZE_CHANGED: reconcileCapture("size-changed"); break;
    case SDL_WINDOWEVENT_RESIZED: reconcileCapture("resized"); break;
    case SDL_WINDOWEVENT_SHOWN: reconcileCapture("shown"); break;
    case SDL_WINDOWEVENT_HIDDEN: reconcileCapture("hidden"); break;
    case SDL_WINDOWEVENT_MINIMIZED: reconcileCapture("minimized"); break;
    case SDL_WINDOWEVENT_MAXIMIZED: reconcileCapture("maximized"); break;
    case SDL_WINDOWEVENT_RESTORED: reconcileCapture("restored", true); break;
    case SDL_WINDOWEVENT_MOVED: reconcileCapture("moved"); break;
#if SDL_VERSION_ATLEAST(2, 0, 18)
    case SDL_WINDOWEVENT_DISPLAY_CHANGED: reconcileCapture("display-changed"); break;
#endif
    }
}

void SdlInputHandler::notifyTouchpadMotion(Uint32 timestamp, Uint32 contactStart)
{
    m_CaptureRecovery.activity(timestamp, contactStart);
}

void SdlInputHandler::notifyKeyboardInput(const SDL_KeyboardEvent& event)
{
    // Match libinput's typewriter set, excluding modifiers, Tab, Caps Lock,
    // Escape and function/media keys. Key contents are never logged.
    const auto code = event.keysym.scancode;
    if (code < SDL_SCANCODE_A || code > SDL_SCANCODE_SLASH ||
            code == SDL_SCANCODE_ESCAPE || code == SDL_SCANCODE_TAB) return;
    const bool pressed = event.type == SDL_KEYDOWN;
    const bool shortcut = event.keysym.mod & (KMOD_CTRL | KMOD_ALT | KMOD_GUI);
    if (!pressed || !shortcut) m_TypingKeys.set(code, pressed);
    m_CaptureRecovery.keyboard(SDL_GetTicks(), unsigned(m_TypingKeys.count()), pressed && !shortcut);
}

void SdlInputHandler::recordMouseSendResult(const char* operation, int result, bool motion, bool absolute)
{
    const Uint32 now = SDL_GetTicks();
    if (result != 0) {
        ++m_MouseDiagnostics.failures;
        if (m_MouseSendFailures.shouldLog(result, now)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Porta input send failed operation=%s result=%d", operation, result);
        }
    }
    else {
        if (motion) {
            if (absolute) ++m_MouseDiagnostics.absolute;
            else ++m_MouseDiagnostics.relative;
        }
        if (motion && !m_SynchronizingMouse) m_CaptureRecovery.lastMouseSent = now;
    }
}

void SdlInputHandler::pollInputHealth()
{
    const Uint32 now = SDL_GetTicks();
    if (now - m_LastInputHealthPoll < 100) return;
    m_LastInputHealthPoll = now;
    const bool focused = captureWindowFocused();
    if (m_CaptureRecovery.retryDue(now, focused)) {
        reconcileCapture("sdl-retry", true);
    }
    if (m_CaptureRecovery.backendResetPending &&
            Sint32(now - m_CaptureRecovery.backendResetAt) >= 0) {
        reconcileCapture("stall-recovery");
    }
    if (m_CaptureRecovery.recoverStall(now, focused)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Porta input stall source=raw-touchpad-no-sdl rawMotionAgeMs=%u "
                    "sdlMotionAgeMs=%u mouseSentAgeMs=%u dwt=not-observed recovery=release",
                    now - m_CaptureRecovery.lastActivity, now - m_CaptureRecovery.lastMouseReceived,
                    now - m_CaptureRecovery.lastMouseSent);
        // Let the compositor actually observe an unconstrained surface before
        // restoring capture on a later event-loop turn. Immediate clear/set in
        // one dispatch does not provide that opportunity on Wayland.
        raiseAllMouseButtons();
        applyCaptureState(false);
#if SDL_VERSION_ATLEAST(2, 0, 18)
        recordSdlResult("stall-constraint-release", SDL_SetWindowMouseRect(m_Window, nullptr));
#endif
#if SDL_VERSION_ATLEAST(2, 0, 15)
        SDL_SetWindowMouseGrab(m_Window, SDL_FALSE);
#else
        SDL_SetWindowGrab(m_Window, SDL_FALSE);
#endif
        m_ConstraintRectEnabled = false;
        m_CaptureRecovery.backendResetPending = true;
        m_CaptureRecovery.backendResetAt = now + 100;
        logCaptureState("stall-release");
    }

    if (now - m_LastInputSummary < 5000) return;
    m_LastInputSummary = now;
    if (m_MouseDiagnostics.failures || m_MouseDiagnostics.uncaptured || m_MouseDiagnostics.synthetic ||
            m_MouseDiagnostics.outside || m_MouseDiagnostics.invalidSize ||
            m_CaptureRecovery.retryPending || m_CaptureRecovery.missingPointer(now, focused) ||
            (m_CaptureRecovery.intended && focused && !isCaptureActive())) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Porta input aggregate received=%llu sentAbs=%llu sentRel=%llu "
                    "dropUncaptured=%llu dropSynthetic=%llu dropOutside=%llu dropInvalidSize=%llu "
                    "sendFailures=%llu intended=%d actual=%d retry=%d rawMotionSeen=%d rawMotionAgeMs=%u "
                    "sdlMotionAgeMs=%u typingKeysHeld=%u typingAgeMs=%u dwt=%s recovery=%s",
                    (unsigned long long)m_MouseDiagnostics.received, (unsigned long long)m_MouseDiagnostics.absolute,
                    (unsigned long long)m_MouseDiagnostics.relative, (unsigned long long)m_MouseDiagnostics.uncaptured,
                    (unsigned long long)m_MouseDiagnostics.synthetic, (unsigned long long)m_MouseDiagnostics.outside,
                    (unsigned long long)m_MouseDiagnostics.invalidSize, (unsigned long long)m_MouseDiagnostics.failures,
                    m_CaptureRecovery.intended, isCaptureActive(), m_CaptureRecovery.retryPending,
                    m_CaptureRecovery.activitySeen, now - m_CaptureRecovery.lastActivity,
                    now - m_CaptureRecovery.lastMouseReceived, m_CaptureRecovery.typingKeysHeld,
                    m_CaptureRecovery.typingSeen ? now - m_CaptureRecovery.lastTyping : 0,
                    m_CaptureRecovery.typingSuppressed(now) ? "possible" : "not-observed",
                    m_CaptureRecovery.stallRecovered ? "awaiting-sdl-motion" : "none");
    }
    m_MouseDiagnostics = {};
}
