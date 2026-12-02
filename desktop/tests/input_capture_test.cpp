// Run via run_input_capture_test.py after a release build. These tests use the
// real input handler with a dummy SDL window and injected SDL/backend results.
#include "../app/streaming/input/input.h"
#include <QGuiApplication>
#include <QAtomicInt>
#include <QSettings>
#include <QTemporaryDir>
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

QAtomicInt g_AsyncLoggingEnabled;
static SDL_Window* window;
static Uint32 ticks = 1000;
static Uint32 flags = SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_MOUSE_FOCUS | SDL_WINDOW_FULLSCREEN_DESKTOP;
static bool mouseFocus = true;
static SDL_bool relative = SDL_FALSE;
static int rectResult = 0, relativeResult = 0, cursorResult = 0, sendResult = 0;
static int rectSets = 0, rectClears = 0, relativeEnables = 0, positions = 0, moves = 0;
static int width = 1280, height = 720;
static int mouseX = -1, mouseY = -1, cursorVisibility = SDL_ENABLE;
static std::vector<std::pair<char, int>> buttons;
static SDL_Rect rect;
static std::vector<std::string> messages;

extern "C" {
Uint32 __wrap_SDL_GetTicks() { return ticks; }
Uint32 __wrap_SDL_GetWindowFlags(SDL_Window*) { return flags; }
SDL_Window* __wrap_SDL_GetMouseFocus() { return mouseFocus ? window : nullptr; }
SDL_Window* __wrap_SDL_GetKeyboardFocus() { return flags & SDL_WINDOW_INPUT_FOCUS ? window : nullptr; }
void __wrap_SDL_GetWindowSize(SDL_Window*, int* w, int* h) { *w = width; *h = height; }
Uint32 __wrap_SDL_GetMouseState(int* x, int* y) { if (x) *x = mouseX < 0 ? width / 2 : mouseX; if (y) *y = mouseY < 0 ? height / 2 : mouseY; return 0; }
int __wrap_SDL_GetNumVideoDisplays() { return 1; }
SDL_bool __wrap_SDL_GetRelativeMouseMode() { return relative; }
int __wrap_SDL_SetRelativeMouseMode(SDL_bool enabled) {
    if (enabled) {
        ++relativeEnables;
        if (relativeResult < 0) return SDL_SetError("injected relative failure");
    }
    relative = enabled;
    return 0;
}
int __wrap_SDL_ShowCursor(int state) {
    if (cursorResult < 0) return SDL_SetError("injected cursor failure");
    cursorVisibility = state;
    return 0;
}
int __wrap_SDL_SetWindowMouseRect(SDL_Window*, const SDL_Rect* r) {
    if (r) { ++rectSets; rect = *r; }
    else ++rectClears;
    return rectResult < 0 ? SDL_SetError("injected constraint failure") : 0;
}
int __wrap_LiSendMousePositionEvent(short, short, short, short) { ++positions; return sendResult; }
int __wrap_LiSendMouseMoveEvent(short, short) { ++moves; return sendResult; }
int __wrap_LiSendMouseButtonEvent(char action, int button) {
    if (sendResult == 0) buttons.emplace_back(action, button);
    return sendResult;
}
int __wrap_LiSendHighResScrollEvent(short) { return sendResult; }
int __wrap_LiSendHighResHScrollEvent(short) { return sendResult; }
}

static size_t logs(const char* needle) {
    size_t count = 0;
    for (const auto& message : messages) if (message.find(needle) != std::string::npos) ++count;
    return count;
}

static void testSuspendedMouseButtons(StreamingPreferences& prefs)
{
    for (int suspension = 0; suspension < 6; ++suspension) {
        buttons.clear();
        {
            SdlInputHandler input(prefs, 1920, 1080);
            input.setWindow(window);
            input.setCaptureActive(true);
            input.m_SwapMouseButtons = true;
            SDL_MouseButtonEvent button = {};
            button.x = width / 2; button.y = height / 2;
            button.state = SDL_PRESSED;
            for (Uint8 id : {SDL_BUTTON_LEFT, SDL_BUTTON_RIGHT, SDL_BUTTON_MIDDLE,
                             SDL_BUTTON_X1, SDL_BUTTON_X2}) {
                button.button = id;
                input.handleMouseButtonEvent(&button);
            }
            assert(buttons.size() == 5 && input.m_MouseButtonsDown.size() == 5);
            assert(buttons[0].second == BUTTON_RIGHT && buttons[1].second == BUTTON_LEFT);
            if (suspension == 0) {
                flags &= ~SDL_WINDOW_INPUT_FOCUS;
                button.button = SDL_BUTTON_LEFT;
                button.state = SDL_RELEASED;
                input.handleMouseButtonEvent(&button); // Before FOCUS_LOST dispatch.
                assert(buttons.size() == 6 && buttons.back().second == BUTTON_RIGHT);
                input.notifyFocusLost();
            }
            else if (suspension == 1) {
                flags &= ~SDL_WINDOW_INPUT_FOCUS;
                input.notifyFocusLost(); // No queued releases at all.
            }
            else if (suspension == 2) {
                flags |= SDL_WINDOW_MINIMIZED;
                SDL_WindowEvent event = {};
                event.event = SDL_WINDOWEVENT_MINIMIZED;
                input.notifyWindowEvent(event);
            }
            else if (suspension == 3) {
                input.m_SpecialKeyCombos[SdlInputHandler::KeyComboUngrabInput].enabled = true;
                SDL_KeyboardEvent key = {};
                key.type = SDL_KEYDOWN; key.state = SDL_PRESSED;
                key.keysym.sym = SDLK_z; key.keysym.scancode = SDL_SCANCODE_Z;
                key.keysym.mod = KMOD_CTRL | KMOD_ALT | KMOD_SHIFT;
                input.handleKeyEvent(&key);
                assert(!input.isCaptureIntended());
            }
            else if (suspension == 4) {
                input.setCaptureActive(false); // Session stream-end path.
            }
            // The final case verifies destructor cleanup independently.
            if (suspension != 5) assert(input.m_MouseButtonsDown.isEmpty());
        }
        assert(buttons.size() == 10);
        for (int hostButton : {BUTTON_LEFT, BUTTON_RIGHT, BUTTON_MIDDLE, BUTTON_X1, BUTTON_X2}) {
            int balance = 0;
            for (const auto& event : buttons) {
                if (event.second == hostButton) balance += event.first == BUTTON_ACTION_PRESS ? 1 : -1;
            }
            assert(balance == 0);
        }
        flags |= SDL_WINDOW_INPUT_FOCUS;
        flags &= ~SDL_WINDOW_MINIMIZED;
    }
}

static void testLetterboxCursor(StreamingPreferences& prefs)
{
    height = 1000;
    SdlInputHandler input(prefs, 1920, 1080);
    input.setWindow(window);
    input.setCaptureActive(true);
    assert(cursorVisibility == SDL_DISABLE);
    SDL_MouseMotionEvent motion = {};
    motion.type = SDL_MOUSEMOTION; motion.x = width / 2; motion.y = 10;
    input.handleMouseMotionEvent(&motion);
    assert(!input.m_MouseWasInVideoRegion && cursorVisibility == SDL_ENABLE);
    mouseFocus = false;
    input.notifyMouseLeave();
    mouseFocus = true;
    mouseX = motion.x; mouseY = motion.y;
    SDL_WindowEvent event = {};
    event.event = SDL_WINDOWEVENT_ENTER;
    const int oldPositions = positions;
    input.notifyWindowEvent(event);
    assert(input.isCaptureActive() && cursorVisibility == SDL_ENABLE && positions == oldPositions);
    input.handleMouseMotionEvent(&motion);
    assert(cursorVisibility == SDL_ENABLE);
    mouseY = height / 2;
    input.notifyWindowEvent(event);
    assert(cursorVisibility == SDL_DISABLE && input.m_MouseWasInVideoRegion);
    input.setCaptureActive(false);
    height = 720;
    mouseX = mouseY = -1;
}

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    QTemporaryDir directory;
    assert(directory.isValid());
    QCoreApplication::setOrganizationName("PortaTest");
    QCoreApplication::setApplicationName("InputCapture");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    assert(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) == 0);
    SDL_LogSetOutputFunction([](void*, int, SDL_LogPriority, const char* message) { messages.emplace_back(message); }, nullptr);
    window = SDL_CreateWindow("Porta input test", 0, 0, width, height, SDL_WINDOW_HIDDEN);
    assert(window);
    auto prefs = StreamingPreferences::get();
    prefs->absoluteMouseMode = true;
    testSuspendedMouseButtons(*prefs);
    testLetterboxCursor(*prefs);
    buttons.clear();
    positions = 0;
    {
        SdlInputHandler input(*prefs, 1920, 1080);
        input.setWindow(window);
        input.setCaptureActive(true);
        assert(input.isCaptureIntended() && input.isCaptureActive());
        assert(input.m_FakeMouseCaptureActive && rectSets > 0);
        assert(rect.w == 1280 && rect.h == 720);
        const auto baseline = input.m_CaptureRecovery.lastMouseSent;
        assert(baseline == ticks); // Synthetic cursor sync does not prove real input delivery.

        SDL_WindowEvent event = {};
        mouseFocus = false;
        event.event = SDL_WINDOWEVENT_LEAVE;
        input.notifyWindowEvent(event);
        assert(input.isCaptureIntended() && !input.isCaptureActive() && input.m_FakeMouseCaptureActive);
        mouseFocus = true;
        event.event = SDL_WINDOWEVENT_ENTER;
        input.notifyWindowEvent(event);
        assert(input.isCaptureActive());
        mouseFocus = false;
        input.notifyMouseLeave();
        mouseFocus = true;
        input.notifyWindowEvent(event); // Every ENTER, not only the first one.
        assert(input.isCaptureActive());

        flags &= ~SDL_WINDOW_INPUT_FOCUS;
        input.notifyFocusLost();
        assert(input.isCaptureIntended() && !input.isCaptureActive() && !input.m_FakeMouseCaptureActive);
        flags |= SDL_WINDOW_INPUT_FOCUS;
        input.notifyFocusGained();
        assert(input.isCaptureActive());
        flags |= SDL_WINDOW_MINIMIZED;
        event.event = SDL_WINDOWEVENT_MINIMIZED;
        input.notifyWindowEvent(event);
        assert(input.isCaptureIntended() && !input.isCaptureActive() && !input.m_ConstraintRectEnabled);
        flags &= ~SDL_WINDOW_MINIMIZED;
        event.event = SDL_WINDOWEVENT_RESTORED;
        input.notifyWindowEvent(event);
        assert(input.isCaptureActive());

        // A successful renderer shortcut must see fresh geometry, and the
        // post-renderer reconciliation must rebuild it again for a new surface.
        width = 1600; height = 1000;
        const int oldSets = rectSets;
        event.event = SDL_WINDOWEVENT_SIZE_CHANGED;
        input.notifyWindowEvent(event);
        assert(rectSets > oldSets && rect.w == 1600 && rect.h == 900 && rect.y == 50);
        input.reconcileCapture("renderer-shortcut", true);
        assert(rectSets > oldSets + 1 && rect.w == 1600 && rect.h == 900 && rect.y == 50);
        assert(rectClears >= rectSets);
        event.event = SDL_WINDOWEVENT_DISPLAY_CHANGED;
        input.notifyWindowEvent(event);

        // Exercise the real Ctrl+Alt+Shift+Z dispatch while observed capture is
        // already missing. Toggling observed state would accidentally recapture.
        mouseFocus = false;
        input.m_SpecialKeyCombos[SdlInputHandler::KeyComboUngrabInput].enabled = true;
        SDL_KeyboardEvent key = {};
        key.type = SDL_KEYDOWN; key.state = SDL_PRESSED;
        key.keysym.sym = SDLK_z; key.keysym.scancode = SDL_SCANCODE_Z;
        key.keysym.mod = KMOD_CTRL | KMOD_ALT | KMOD_SHIFT;
        input.handleKeyEvent(&key);
        assert(!input.isCaptureIntended() && !input.isCaptureActive());
        mouseFocus = true;
        for (Uint8 transition : {SDL_WINDOWEVENT_ENTER, SDL_WINDOWEVENT_FOCUS_GAINED,
                                SDL_WINDOWEVENT_RESTORED, SDL_WINDOWEVENT_SIZE_CHANGED}) {
            event.event = transition;
            input.notifyWindowEvent(event);
            assert(!input.isCaptureIntended() && !input.isCaptureActive());
        }
        key.keysym.sym = SDLK_m; key.keysym.scancode = SDL_SCANCODE_M;
        input.handleKeyEvent(&key);
        assert(!input.isCaptureIntended() && !input.m_AbsoluteMouseMode);
        input.handleKeyEvent(&key);
        assert(!input.isCaptureIntended() && input.m_AbsoluteMouseMode);
        key.keysym.sym = SDLK_z; key.keysym.scancode = SDL_SCANCODE_Z;
        ticks += 6000;
        input.notifyTouchpadMotion(ticks, 100);
        input.pollInputHealth();
        assert(!input.isCaptureIntended() && logs("reason=stall-recovery") == 0);
        input.handleKeyEvent(&key);
        assert(input.isCaptureIntended() && input.isCaptureActive());

        // Constraint errors produce immediate diagnostics and a scheduled retry.
        rectResult = -1;
        input.reconcileCapture("injected-constraint-failure");
        assert(input.m_CaptureRecovery.retryPending);
        assert(!input.m_ConstraintRectEnabled && logs("injected constraint failure") > 0);
        const auto retry = input.m_CaptureRecovery.nextRetry;
        const int failedSets = rectSets;
        ticks = retry - 1;
        input.pollInputHealth();
        assert(rectSets == failedSets);
        rectResult = 0;
        ticks = retry + 100;
        input.pollInputHealth();
        assert(!input.m_CaptureRecovery.retryPending && input.m_ConstraintRectEnabled);

        // Keyboard-only activity never triggers pointer recovery. Repeats
        // keep one held key, shortcut modifiers do not start DWT diagnostics.
        messages.clear();
        SDL_KeyboardEvent typing = {};
        typing.type = SDL_KEYDOWN; typing.keysym.scancode = SDL_SCANCODE_A;
        for (int second = 0; second < 10; ++second) {
            ticks += 1000;
            typing.repeat = second != 0;
            input.notifyKeyboardInput(typing);
            input.pollInputHealth();
        }
        assert(input.m_CaptureRecovery.typingKeysHeld == 1 && logs("stall-release") == 0);
        typing.type = SDL_KEYUP;
        input.notifyKeyboardInput(typing);
        assert(input.m_CaptureRecovery.typingKeysHeld == 0);
        ticks += 2000;
        typing.type = SDL_KEYDOWN; typing.keysym.mod = KMOD_CTRL;
        const auto lastTyping = input.m_CaptureRecovery.lastTyping;
        input.notifyKeyboardInput(typing);
        assert(input.m_CaptureRecovery.lastTyping == lastTyping && input.m_CaptureRecovery.typingKeysHeld == 0);
        typing.keysym.mod = KMOD_NONE;
        // A contact initiated while typing is logged as possible upstream DWT,
        // without cycling the pointer constraints.
        input.notifyKeyboardInput(typing);
        const Uint32 typingContact = ticks;
        for (int second = 0; second <= 10; ++second) {
            ticks += 1000;
            input.notifyTouchpadMotion(ticks, typingContact);
            input.pollInputHealth();
        }
        assert(logs("dwt=possible") > 0 && logs("stall-release") == 0);
        typing.type = SDL_KEYUP;
        input.notifyKeyboardInput(typing);
        ticks += 2100;
        messages.clear();

        // Require sustained raw single-finger motion with no SDL motion.
        // Recovery releases the constraint for a compositor turn, then restores
        // it. Synthetic synchronization cannot confirm that input resumed.
        for (int second = 0; second <= 5; ++second) {
            ticks += 1000;
            input.notifyTouchpadMotion(ticks, 100);
            input.pollInputHealth();
        }
        assert(logs("reason=stall-release") == 1);
        assert(!input.m_ConstraintRectEnabled && input.m_CaptureRecovery.backendResetPending);
        // ENTER/resize during the release window must not re-apply early.
        input.reconcileCapture("pointer-enter");
        assert(!input.m_ConstraintRectEnabled && input.m_CaptureRecovery.backendResetPending);
        ticks += 100;
        input.pollInputHealth();
        const size_t recoveries = logs("reason=stall-recovery");
        assert(recoveries == 1 && input.m_ConstraintRectEnabled);
        for (int second = 0; second < 20; ++second) {
            ticks += 1000;
            input.notifyTouchpadMotion(ticks, 100);
            input.pollInputHealth();
        }
        assert(logs("reason=stall-recovery") == recoveries);
        assert(logs("recovery=awaiting-sdl-motion") > 0);

        // Both absolute and relative sends count failures without claiming a
        // successful delivery. The very first failure is logged immediately.
        messages.clear();
        sendResult = -7;
        SDL_MouseMotionEvent motion = {};
        motion.type = SDL_MOUSEMOTION; motion.x = 500; motion.y = 500;
        motion.xrel = 2; motion.yrel = 3;
        const auto lastSent = input.m_CaptureRecovery.lastMouseSent;
        input.handleMouseMotionEvent(&motion);
        assert(logs("send failed operation=position result=-7") == 1);
        assert(input.m_CaptureRecovery.lastMouseSent == lastSent && input.m_MouseDiagnostics.failures == 1);
        input.handleMouseMotionEvent(&motion);
        assert(logs("send failed") == 1);
        ticks += 5001;
        input.handleMouseMotionEvent(&motion);
        assert(logs("send failed") == 2);
        input.pollInputHealth();
        assert(logs("aggregate") == 1 && logs("sendFailures=3") == 1);
        sendResult = 0;
        input.handleMouseMotionEvent(&motion);
        assert(input.m_CaptureRecovery.lastMouseSent == ticks && input.m_MouseDiagnostics.absolute > 0);

        input.setCaptureActive(false);
        input.m_AbsoluteMouseMode = false;
        relativeResult = -1;
        input.setCaptureActive(true);
        assert(input.m_CaptureRecovery.retryPending && logs("injected relative failure") > 0);
        relativeResult = 0;
        ticks = input.m_CaptureRecovery.nextRetry + 100;
        input.pollInputHealth();
        assert(relative && input.isCaptureActive() && !input.m_CaptureRecovery.retryPending);
        sendResult = 3;
        ticks += 5001;
        input.handleMouseMotionEvent(&motion);
        assert(moves > 0 && logs("send failed operation=move result=3") == 1);
        sendResult = 0;
        input.handleMouseMotionEvent(&motion);
        assert(input.m_MouseDiagnostics.relative > 0);

        // Cursor hiding is also fallible, and focus loss suppresses retries.
        input.setCaptureActive(false);
        input.m_AbsoluteMouseMode = true;
        cursorResult = -1;
        input.setCaptureActive(true);
        assert(input.m_CaptureRecovery.retryPending && !input.isCaptureActive());
        flags &= ~SDL_WINDOW_INPUT_FOCUS;
        const int before = rectSets;
        ticks += 6000;
        input.pollInputHealth();
        assert(rectSets == before);
        cursorResult = 0;
        flags |= SDL_WINDOW_INPUT_FOCUS;
        input.notifyFocusGained();
        assert(input.isCaptureActive() && !input.m_CaptureRecovery.retryPending);
        input.m_MouseDiagnostics = {};
        input.m_CaptureRecovery.activitySeen = false;
        messages.clear();
        ticks += 6000;
        input.pollInputHealth();
        assert(logs("aggregate") == 0 && logs("stall") == 0);
        input.setCaptureActive(false);
        // Healthy idle windows stay quiet; a deliberately released cursor is
        // not a stall even if local input continues.
        input.m_MouseDiagnostics = {};
        messages.clear();
        ticks += 6000;
        input.notifyTouchpadMotion(ticks, 100);
        input.pollInputHealth();
        assert(logs("aggregate") == 0 && logs("stall") == 0);
    }

    CaptureRecovery recovery;
    recovery.setIntent(true, UINT32_MAX - 100);
    recovery.failed(UINT32_MAX - 100);
    assert(!recovery.retryDue(148, true) && recovery.retryDue(149, true));
    for (int i = 0; i < 20; ++i) recovery.failed(1000);
    assert(recovery.nextRetry == 6000 && !recovery.retryDue(6000, false));
    recovery.succeeded();
    assert(!recovery.retryPending && recovery.failures == 0);
    MouseSendFailures limiter;
    assert(limiter.shouldLog(-1, 0));
    assert(!limiter.shouldLog(-1, 4999) && limiter.shouldLog(-1, 5000));
    assert(!limiter.shouldLog(0, 10000));
    SDL_DestroyWindow(window);
    SDL_Quit();
    std::cout << "Input capture tests passed: intent/focus/ENTER/restore, deliberate release, constraints, "
                 "bounded retry, watchdog, send failures, clock wraparound\n";
}
