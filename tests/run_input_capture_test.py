#!/usr/bin/env python3
"""Link the real app objects into an SDL-dummy capture regression test.

Usage: python3 tests/run_input_capture_test.py /absolute/path/to/build/app
Build the app with qmake6 CONFIG+=release first. No desktop window, stream,
running client, evdev device, or compositor is used by this test.
"""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def block(text, start):
    opening = text.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[opening + 1:end - 1]


# Guard the session wiring too: these are the precise early-return paths that
# previously bypassed the runtime geometry updates exercised by the C++ test.
session = (ROOT / "app/streaming/session.cpp").read_text()
dispatch = session[session.index("        case SDL_WINDOWEVENT:\n"):]
assert dispatch.index("notifyWindowEvent(event.window)") < dispatch.index("m_FlushingWindowEventsRef > 0")
shortcut = block(dispatch, dispatch.index("if (!forceRecreation && m_VideoDecoder->notifyWindowChanged"))
assert shortcut.index('reconcileCapture("renderer-shortcut", true)') < shortcut.rindex("break;")
assert 'reconcileCapture("renderer-recreated", true)' in dispatch
assert "needsFirstEnterCapture" not in session
print("Session renderer-shortcut/flush/recreation routing guards passed", flush=True)

build = Path(sys.argv[1]).resolve()
makefile = (build / "Makefile.Release").read_text().replace("\\\n", " ")
variables = dict(re.findall(r"^(\w+)\s*=\s*(.*)$", makefile, re.MULTILINE))


def args(name):
    value = variables[name]
    while "$(" in value:
        value = re.sub(r"\$\((\w+)\)", lambda match: variables.get(match[1], ""), value)
    return shlex.split(value)


wrappers = ["SDL_GetTicks", "SDL_GetWindowFlags", "SDL_GetMouseFocus", "SDL_GetKeyboardFocus",
            "SDL_GetWindowSize", "SDL_GetMouseState", "SDL_GetNumVideoDisplays",
            "SDL_GetRelativeMouseMode", "SDL_SetRelativeMouseMode", "SDL_ShowCursor",
            "SDL_SetWindowMouseRect", "LiSendMousePositionEvent", "LiSendMouseMoveEvent",
            "LiSendMouseButtonEvent", "LiSendHighResScrollEvent", "LiSendHighResHScrollEvent"]
with tempfile.TemporaryDirectory(prefix="input-capture-", dir=build) as scratch:
    object_file = str(Path(scratch) / "test.o")
    binary = str(Path(scratch) / "test")
    subprocess.run(args("CXX") + args("CXXFLAGS") + args("INCPATH") +
                   ["-UNDEBUG", "-fno-access-control", "-c", str(ROOT / "tests/input_capture_test.cpp"),
                    "-o", object_file], cwd=build, check=True)
    objects = [str(build / obj) for obj in args("OBJECTS") if Path(obj).name != "main.o"]
    subprocess.run(args("CXX") + args("LFLAGS") + [object_file] + objects + args("LIBS") +
                   [f"-Wl,--wrap={name}" for name in wrappers] + ["-o", binary], cwd=build, check=True)
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", SDL_VIDEODRIVER="dummy",
               SDL_AUDIODRIVER="dummy", XDG_CONFIG_HOME=scratch, XDG_CACHE_HOME=scratch)
    subprocess.run([binary], cwd=build, env=env, check=True, timeout=30)
