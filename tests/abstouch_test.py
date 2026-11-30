#!/usr/bin/env python3
"""Compile the production absolute-touch methods with a small SDL/input fixture.

The fixture replaces the large session input class declaration, retaining the
production method bodies, real SDL window coordinates, and common-c API types.
Run: python3 tests/abstouch_test.py
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = r'''
#include <SDL.h>
#include <QtCore>
#include <Limelight.h>
#include <cassert>
#include <vector>
class SdlInputHandler {
public:
    static Uint32 longPressTimerCallback(Uint32, void*);
    void disableTouchFeedback();
    void handleAbsoluteFingerEvent(SDL_TouchFingerEvent*);
    void emulateAbsoluteFingerEvent(SDL_TouchFingerEvent*);
    SDL_Window* m_Window = nullptr;
    int m_StreamWidth = 1920, m_StreamHeight = 1080;
    SDL_TouchFingerEvent m_LastTouchDownEvent{}, m_LastTouchUpEvent{};
    SDL_TimerID m_LongPressTimer = 0;
    bool m_DisabledTouchFeedback = false;
};
class StreamUtils {
public:
    // Tests use equal video/window dimensions, so the video fills the window.
    static void scaleSourceToDestinationSurface(SDL_Rect*, SDL_Rect*) {}
};
struct Event { int kind, x, y; };
static std::vector<Event> events;
static uint32_t hostFlags;
uint32_t LiGetHostFeatureFlags() { return hostFlags; }
int LiSendMousePositionEvent(short, short, short, short) {
    assert(false && "Touch fallback called the physical mouse API"); return 0;
}
int LiSendTouchAsMousePositionEvent(short x, short y, short w, short h) {
    assert(w == 1920 && h == 1080);
    events.push_back({0, x, y}); return 0;
}
int LiSendMouseButtonEvent(char action, int button) {
    events.push_back({1, action, button}); return 0;
}
int LiSendTouchEvent(uint8_t, uint32_t, float, float, float, float, float, uint16_t) {
    events.push_back({2, 0, 0}); return 0;
}
int LiSendPenEvent(uint8_t, uint8_t, uint8_t, float, float, float, float, float, uint16_t, uint8_t) {
    assert(false); return 0;
}
'''
CHECKS = r'''
int main() {
    assert(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) == 0);
    SdlInputHandler input;
    input.m_Window = SDL_CreateWindow("touch-test", 0, 0, 1920, 1080, SDL_WINDOW_HIDDEN);
    assert(input.m_Window);
    SDL_TouchFingerEvent finger{};
    finger.fingerId = 1; finger.timestamp = 1000;
    finger.type = SDL_FINGERDOWN; finger.x = 0.25f; finger.y = 0.5f;
    input.handleAbsoluteFingerEvent(&finger);
    assert(events.size() == 2);
    assert(events[0].kind == 0 && events[0].x == 480 && events[0].y == 540);
    assert(events[1].kind == 1 && events[1].x == BUTTON_ACTION_PRESS && events[1].y == BUTTON_LEFT);
    input.longPressTimerCallback(0, nullptr);
    assert(events.size() == 4);
    assert(events[2].kind == 1 && events[2].x == BUTTON_ACTION_RELEASE && events[2].y == BUTTON_LEFT);
    assert(events[3].kind == 1 && events[3].x == BUTTON_ACTION_PRESS && events[3].y == BUTTON_RIGHT);
    finger.type = SDL_FINGERUP; finger.timestamp = 1700;
    input.handleAbsoluteFingerEvent(&finger);
    assert(events.size() == 7 && events[4].kind == 0);
    assert(events[5].x == BUTTON_ACTION_RELEASE && events[5].y == BUTTON_LEFT);
    assert(events[6].x == BUTTON_ACTION_RELEASE && events[6].y == BUTTON_RIGHT);

    events.clear();
    finger.type = SDL_FINGERDOWN; finger.timestamp = 2000;
    input.handleAbsoluteFingerEvent(&finger);
    finger.type = SDL_FINGERMOTION; finger.x = 0.5f;
    input.handleAbsoluteFingerEvent(&finger);
    assert(input.m_LongPressTimer == 0);
    finger.type = SDL_FINGERUP;
    input.handleAbsoluteFingerEvent(&finger);
    assert(events.size() == 6 && events[2].kind == 0 && events[2].x == 960);

    events.clear(); hostFlags = LI_FF_PEN_TOUCH_EVENTS;
    input.m_DisabledTouchFeedback = true;
    finger.type = SDL_FINGERDOWN;
    input.handleAbsoluteFingerEvent(&finger);
    assert(events.size() == 1 && events[0].kind == 2);
    SDL_DestroyWindow(input.m_Window);
    SDL_Quit();
}
'''

source = (ROOT / 'app/streaming/input/abstouch.cpp').read_text()
source = source.replace('#include "input.h"', FIXTURE, 1)
source = source.replace('#include "streaming/streamutils.h"', '', 1)
flags = shlex.split(subprocess.check_output(
    ['pkg-config', '--cflags', '--libs', 'Qt6Core', 'sdl2'], text=True))
with tempfile.TemporaryDirectory(prefix='moonlight-abstouch-') as temporary:
    cpp = Path(temporary) / 'abstouch_test.cpp'
    executable = Path(temporary) / 'abstouch_test'
    cpp.write_text(source + CHECKS)
    subprocess.run(['c++', '-std=c++17', '-UNDEBUG', str(cpp), '-o', str(executable),
                    '-I' + str(ROOT / 'app'),
                    '-I' + str(ROOT / 'moonlight-common-c/moonlight-common-c/src'),
                    *flags], check=True)
    subprocess.run([str(executable)], check=True, env={**os.environ, 'SDL_VIDEODRIVER': 'dummy'})
print('PASS: marked fallback, long press, drag, native touch passthrough')
