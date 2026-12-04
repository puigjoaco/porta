#!/usr/bin/env python3
"""Run Session::exec with no video in dummy SDL, or private virtual KWin.

Usage: python3 tests/run_session_event_loop_test.py /build/app [--wayland]
The Wayland check uses no shared seat, host, stream, or user settings.
"""
import os
from pathlib import Path
import re
import shlex
import signal
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
BUILD = Path(sys.argv[1]).resolve()

if "--inner" in sys.argv:
    runtime = Path(os.environ["XDG_RUNTIME_DIR"])
    assert runtime.name.startswith("porta-session-loop-")
    with (runtime / "kwin.log").open("w") as log:
        kwin = subprocess.Popen([
            "kwin_wayland", "--virtual", "--width", "800", "--height", "600",
            "--output-count", "1", "--socket", "porta-session-loop",
            "--no-lockscreen", "--no-kactivities",
        ], stdout=log, stderr=log)
        print(f"Private KWin pid={kwin.pid} runtime={runtime}", flush=True)
        try:
            deadline = time.monotonic() + 20
            while not (runtime / "porta-session-loop").is_socket():
                assert kwin.poll() is None, (runtime / "kwin.log").read_text()
                assert time.monotonic() < deadline, "Private KWin startup timeout"
                time.sleep(.05)
            for mode in ("idle", "busy"):
                subprocess.run([os.environ["PORTA_SESSION_LOOP_BINARY"], mode],
                               check=True, timeout=15)
            # Exercise a real compositor close on Qt's separate Wayland
            # connection while Session::exec waits on SDL's connection.
            import dbus
            client = subprocess.Popen([os.environ["PORTA_SESSION_LOOP_BINARY"], "native-close"],
                                      stdout=subprocess.PIPE, text=True)
            try:
                while client.stdout.readline().strip() != "READY native-close":
                    assert client.poll() is None, "Client exited before native close"
                time.sleep(.4)
                script = runtime / "close.js"
                script.write_text('workspace.windowList().forEach(function(w) {'
                                  'print("SESSION_LOOP_WINDOW " + w.caption);'
                                  'if (w.caption === "Porta event loop test") w.closeWindow();'
                                  '});')
                bus = dbus.SessionBus()
                scripting = dbus.Interface(bus.get_object("org.kde.KWin", "/Scripting"),
                                          "org.kde.kwin.Scripting")
                script_id = scripting.loadScript(str(script))
                assert script_id >= 0
                dbus.Interface(bus.get_object("org.kde.KWin", f"/Scripting/Script{script_id}"),
                               "org.kde.kwin.Script").run()
                assert client.wait(timeout=8) == 0, (runtime / "kwin.log").read_text()
                print(client.stdout.read(), end="", flush=True)
            finally:
                if client.poll() is None:
                    client.kill()
                    client.wait(timeout=5)
        finally:
            kwin.terminate()
            try:
                kwin.wait(timeout=5)
            except subprocess.TimeoutExpired:
                kwin.kill()
                kwin.wait(timeout=5)
            print(f"Cleaned private KWin pid={kwin.pid}: {kwin.returncode}", flush=True)
    sys.exit(0)

variables = dict(re.findall(r"^(\w+)\s*=\s*(.*)$",
                           (BUILD / "Makefile.Release").read_text().replace("\\\n", " "),
                           re.MULTILINE))


def args(name):
    value = variables[name]
    while "$(" in value:
        value = re.sub(r"\$\((\w+)\)", lambda m: variables.get(m[1], ""), value)
    return shlex.split(value)


with tempfile.TemporaryDirectory(prefix="porta-session-loop-") as temporary:
    runtime = Path(temporary)
    obj, binary = str(runtime / "test.o"), str(runtime / "test")
    subprocess.run(args("CXX") + args("CXXFLAGS") + args("INCPATH") + [
        "-UNDEBUG", "-fno-access-control", "-c",
        str(ROOT / "tests/session_event_loop_test.cpp"), "-o", obj,
    ], cwd=BUILD, check=True)
    objects = [str(BUILD / obj) for obj in args("OBJECTS") if Path(obj).name != "main.o"]
    subprocess.run(args("CXX") + args("LFLAGS") + [obj] + objects + args("LIBS") +
                   ["-o", binary], cwd=BUILD, check=True)
    env = dict(os.environ)
    for key in ("DISPLAY", "DBUS_SESSION_BUS_ADDRESS", "SESSION_MANAGER", "PIPEWIRE_REMOTE"):
        env.pop(key, None)
    for kind in ("CONFIG", "DATA", "CACHE", "STATE"):
        path = runtime / kind.lower()
        path.mkdir()
        env["XDG_" + kind + "_HOME"] = str(path)
    env.update(XDG_RUNTIME_DIR=temporary, QT_QUICK_BACKEND="software",
               SDL_JOYSTICK_HIDAPI="0", SDL_JOYSTICK_DEVICE="/dev/null",
               SDL_AUDIODRIVER="dummy", QT_NO_XDG_DESKTOP_PORTAL="1")
    if "--wayland" not in sys.argv:
        env.update(QT_QPA_PLATFORM="offscreen", SDL_VIDEODRIVER="dummy")
        for mode in ("idle", "busy"):
            subprocess.run(["unshare", "-Urn", binary, mode], cwd=runtime,
                           env=env, check=True, timeout=15)
    else:
        env.update(WAYLAND_DISPLAY="porta-session-loop", QT_QPA_PLATFORM="wayland",
                   SDL_VIDEODRIVER="wayland", KWIN_WAYLAND_NO_PERMISSION_CHECKS="1",
                   KWIN_COMPOSE="O2", PORTA_SESSION_LOOP_BINARY=binary)
        # Only expose GPU nodes: the fixture cannot open physical input devices.
        command = ["bwrap", "--die-with-parent", "--unshare-net", "--dev-bind", "/", "/", "--dev", "/dev",
                   "--dir", "/dev/dri"]
        nodes = [p for p in Path("/dev/dri").iterdir()
                 if re.fullmatch(r"card\d+|renderD\d+", p.name)]
        # KWin's virtual backend can otherwise choose NVIDIA without its device
        # nodes. Prefer the Intel GPU on hybrid hosts, as the stream probe does.
        intel = [p for p in nodes if (Path("/sys/class/drm") / p.name /
                                     "device/vendor").read_text().strip() == "0x8086"]
        for node in intel or nodes:
            command += ["--dev-bind", str(node), str(node)]
        command += ["--", "dbus-run-session", "--", sys.executable, __file__, str(BUILD), "--inner"]
        process = subprocess.Popen(command, cwd=runtime, env=env, start_new_session=True)
        try:
            assert process.wait(timeout=50) == 0
        finally:
            try:
                os.killpg(process.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
            process.wait(timeout=5)
