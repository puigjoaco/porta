#!/usr/bin/python3
"""Measure Sunshine packet mapping in private KWin at 1x/2.5x, portrait/landscape.

Usage: ~/.local/bin/heavy python3 tests/integration/linux/kwin_mouse_nested.py
Sunshine uses a fake HID backend; its recorded mapping is replayed through the
production shared fake-input source. This intentionally does NOT test uinput/libinput:
uinput is a shared kernel seat and would move the user's live desktop cursor.
"""
import json
import array
import socket
import threading
import os
from pathlib import Path
import select
import signal
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[3]


def run(*args, cwd=None):
    result = subprocess.run(args, cwd=cwd, capture_output=True, text=True, timeout=30)
    if result.returncode:
        raise RuntimeError(f"{args}: {result.stdout}\n{result.stderr}")
    return result.stdout.strip()


def outer():
    with tempfile.TemporaryDirectory(prefix="sunshine-mouse-") as directory:
        env = os.environ.copy()
        for key in ("DISPLAY", "SESSION_MANAGER", "DBUS_SESSION_BUS_ADDRESS", "DBUS_STARTER_ADDRESS", "DBUS_STARTER_BUS_TYPE", "PIPEWIRE_REMOTE"):
            env.pop(key, None)
        for name in ("RUNTIME", "CONFIG", "DATA", "STATE", "CACHE"):
            path = Path(directory) / name.lower()
            path.mkdir(mode=0o700)
            env[f"XDG_{name}_DIR" if name == "RUNTIME" else f"XDG_{name}_HOME"] = str(path)
        env.update(WAYLAND_DISPLAY="mouse-test", QT_QPA_PLATFORM="wayland", QT_QUICK_BACKEND="software",
                   KWIN_WAYLAND_NO_PERMISSION_CHECKS="1", KWIN_COMPOSE="O2", QT_NO_XDG_DESKTOP_PORTAL="1",
                   KDE_DEBUG="1", XDG_CURRENT_DESKTOP="KDE", SUNSHINE_MOUSE_ROOT=directory)
        env["GCOV_PREFIX"] = str(Path(directory) / "gcov")
        process = subprocess.Popen(["dbus-run-session", "--", sys.executable, str(__file__), "--inner"], env=env, start_new_session=True)
        try:
            return process.wait(timeout=150)
        finally:
            try:
                os.killpg(process.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass


class WaylandProxy:
    """A private socket transport fault, including transparent keymap FD forwarding."""
    def __init__(self, path, target):
        self.listener = socket.socket(socket.AF_UNIX)
        self.listener.bind(str(path))
        self.listener.listen()
        self.target = str(target)
        self.connections = set()
        self.lock = threading.Lock()
        self.closed = False
        self.requests = threading.Event()
        self.requests.set()
        self.thread = threading.Thread(target=self.accept, daemon=True)
        self.thread.start()

    def accept(self):
        while not self.closed:
            try:
                client, _ = self.listener.accept()
                upstream = socket.socket(socket.AF_UNIX)
                upstream.connect(self.target)
            except OSError:
                return
            with self.lock:
                self.connections.update((client, upstream))
            for first, second in ((client, upstream), (upstream, client)):
                threading.Thread(target=self.forward, args=(first, second, first is client), daemon=True).start()

    def forward(self, first, second, request):
        try:
            while True:
                data, ancillary, _, _ = first.recvmsg(65536, socket.CMSG_SPACE(256))
                if not data:
                    break
                descriptors = array.array("i")
                for level, kind, payload in ancillary:
                    if level == socket.SOL_SOCKET and kind == socket.SCM_RIGHTS:
                        descriptors.frombytes(payload[:len(payload) - len(payload) % descriptors.itemsize])
                try:
                    if request:
                        self.requests.wait()
                    sent = second.sendmsg([data], ancillary)
                    if sent < len(data):
                        second.sendall(data[sent:])
                finally:
                    for fd in descriptors:
                        os.close(fd)
        except OSError:
            pass
        finally:
            for endpoint in (first, second):
                try:
                    endpoint.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
            with self.lock:
                self.connections.discard(first)
            first.close()

    def fail_connections(self):
        with self.lock:
            for connection in self.connections:
                try:
                    connection.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass

        self.requests.set()

    def close(self):
        self.closed = True
        try:
            self.listener.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.listener.close()
        self.fail_connections()
        self.thread.join(timeout=1)


def inner():
    import dbus
    import dbus.service
    from dbus.mainloop.glib import DBusGMainLoop
    from gi.repository import GLib
    import threading

    assert "/sunshine-mouse-" in os.environ["XDG_RUNTIME_DIR"]
    directory = Path(os.environ["SUNSHINE_MOUSE_ROOT"])
    DBusGMainLoop(set_as_default=True)
    bus = dbus.SessionBus()
    positions = []

    class Reporter(dbus.service.Object):
        def __init__(self):
            self.name = dbus.service.BusName("org.sunshine.MouseTest", bus)
            super().__init__(bus, "/MouseTest")

        @dbus.service.method("org.sunshine.MouseTest", in_signature="dd", out_signature="")
        def Position(self, x, y):
            positions.append((float(x), float(y)))

    reporter = Reporter()
    loop = GLib.MainLoop()
    dispatch = threading.Thread(target=loop.run)
    dispatch.start()
    children = []
    logs = []
    try:
        protocol = ROOT / "third-party/plasma-wayland-protocols/src/protocols/fake-input.xml"
        run("wayland-scanner", "client-header", str(protocol), str(directory / "fake-input.h"))
        run("wayland-scanner", "private-code", str(protocol), str(directory / "fake-input.c"))
        keystate = ROOT / "third-party/plasma-wayland-protocols/src/protocols/keystate.xml"
        run("wayland-scanner", "client-header", str(keystate), str(directory / "keystate.h"))
        run("wayland-scanner", "private-code", str(keystate), str(directory / "keystate.c"))
        for protocol in ("fake-input", "keystate"):
            run("cc", "-c", str(directory / (protocol + ".c")), "-o", str(directory / (protocol + ".o")))
        run("c++", "-std=c++23", "-o", str(directory / "inject"), "-I" + str(directory), "-I" + str(ROOT),
            str(Path(__file__).with_name("kwin_mouse_inject.cc")), str(ROOT / "src/platform/linux/kwin_text.cpp"),
            str(directory / "fake-input.o"), str(directory / "keystate.o"), "-lwayland-client",
            *run("pkg-config", "--cflags", "--libs", "gio-2.0", "xkbcommon").split())
        run("c++", str(Path(__file__).with_name("kwin_pointer_qt.cc")), "-o", str(directory / "pointer-app"),
            *run("pkg-config", "--cflags", "--libs", "Qt6Widgets").split())
        results = directory / "sunshine.json"
        run(str(ROOT / "cmake-build-kwin/tests/test_sunshine"),
            "--gtest_filter=InputGamepadSessionTest.MapsMousePacketsAcrossOrientationScaleAndDesktopOffset",
            "--gtest_output=json:" + str(results), cwd=directory)
        test = json.loads(results.read_text())["testsuites"][0]["testsuite"][0]
        cases = [json.loads(value) for key, value in test.items() if key.startswith("mouse_case_")]
        assert len(cases) == 8
        log = (directory / "kwin.log").open("w")
        logs.append(log)
        kwin = subprocess.Popen(["kwin_wayland", "--virtual", "--width", "1440", "--height", "3120", "--output-count", "1", "--socket", "mouse-test", "--no-lockscreen", "--no-kactivities"], stdout=log, stderr=log)
        children.append(kwin)
        deadline = time.monotonic() + 15
        while not (Path(os.environ["XDG_RUNTIME_DIR"]) / "mouse-test").is_socket() or not bus.name_has_owner("org.kde.KWin"):
            assert kwin.poll() is None, (directory / "kwin.log").read_text()
            assert time.monotonic() < deadline, "KWin startup timed out"
            time.sleep(.05)

        def outputs():
            return json.loads(run("kscreen-doctor", "-j"))["outputs"]

        proxy = WaylandProxy(Path(os.environ["XDG_RUNTIME_DIR"]) / "mouse-proxy",
                             Path(os.environ["XDG_RUNTIME_DIR"]) / "mouse-test")
        input_log = (directory / "input.log").open("w")
        logs.append(input_log)
        input_env = os.environ.copy()
        input_env["WAYLAND_DISPLAY"] = "mouse-proxy"
        injector = subprocess.Popen([str(directory / "inject")], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=input_log, text=True, env=input_env)
        children.append(injector)

        def inject(kind, x, y, expected="ok"):
            injector.stdin.write(f"{kind} {x} {y}\n")
            injector.stdin.flush()
            assert select.select([injector.stdout], [], [], 5)[0], "input acknowledgment timeout"
            assert injector.stdout.readline().strip() == expected, "private input failed"

        def cursor():
            index = len(positions)
            script = directory / "cursor.js"
            script.write_text('callDBus("org.sunshine.MouseTest","/MouseTest","org.sunshine.MouseTest","Position",workspace.cursorPos.x,workspace.cursorPos.y);')
            name = "sunshine-mouse-test"
            script_id = run("qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.loadScript", str(script), name)
            try:
                run("qdbus6", "org.kde.KWin", "/Scripting/Script" + script_id, "org.kde.kwin.Script.run")
                deadline = time.monotonic() + 5
                while len(positions) == index:
                    assert time.monotonic() < deadline, "cursor script timed out"
                    time.sleep(.01)
                return positions[-1]
            finally:
                run("qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.unloadScript", name)

        for case in cases:
            if case["offset"]:
                continue  # Offset/global-desktop mapping is asserted by the real packet test.
            width, height = case["pixels"]
            scale = case["scale"]
            output = outputs()[0]
            size = {"width": width, "height": height}
            if not any(mode["size"] == size for mode in output["modes"]):
                run("kscreen-doctor", f"output.{output['id']}.addCustomMode.{width}.{height}.60000.reduced")
                output = outputs()[0]
            mode = next(mode["id"] for mode in output["modes"] if mode["size"] == size)
            run("kscreen-doctor", f"output.{output['id']}.mode.{mode}", f"output.{output['id']}.scale.{scale}")
            time.sleep(.1)
            measured = []
            for x, y in case["absolute"]:
                # Recorded Sunshine event coordinates are already logical, including scale.
                inject("a", x, y)
                actual = cursor()
                expected = (min(x, case["desktop"][0] - 1), min(y, case["desktop"][1] - 1))
                assert all(abs(a - b) <= 1 for a, b in zip(actual, expected)), (case, actual, expected)
                measured.append(actual)
            inject("a", case["desktop"][0] / 2, case["desktop"][1] / 2)
            start = cursor()
            inject("r", 100, -100)
            end = cursor()
            delta = tuple(b - a for a, b in zip(start, end))
            assert delta == (100, -100), (case, delta)
            print(json.dumps({"pixels": case["pixels"], "scale": scale, "absolute_cursor": measured, "relative_cursor_delta": delta}), flush=True)
        # A compositor stall (session-start or resize modeset) must not disable input for the stream.
        cx, cy = 200, 200  # Inside every tested desktop; the last case may be an offset-only case.

        def stalled(kind, x, y):
            injector.stdin.write(f"{kind} {x} {y}\n")
            injector.stdin.flush()
            assert select.select([injector.stdout], [], [], 10)[0], "stalled input acknowledgment timeout"
            return injector.stdout.readline().strip()

        kwin.send_signal(signal.SIGSTOP)
        try:
            started = time.monotonic()
            assert stalled("x", cx + 7, cy) == "ok"
            elapsed = time.monotonic() - started
            assert elapsed < .1, ("pointer waited for stopped compositor", elapsed)
            print(f"PASS stopped-compositor pointer submission {elapsed*1000:.3f} ms (previously ~2000 ms)", flush=True)
            # Fill the socket to cover asynchronous EAGAIN flushing too. The
            # final position must arrive after resume without another event.
            assert stalled("f", 30000, 0) == "ok"
            deadline = time.monotonic() + 4
            while "backpressure >1s" not in (directory / "input.log").read_text():
                assert time.monotonic() < deadline, (directory / "input.log").read_text()
                time.sleep(.02)
            assert (directory / "input.log").read_text().count("backpressure >1s") == 1
            print("PASS sustained socket backpressure emits one warning", flush=True)
        finally:
            kwin.send_signal(signal.SIGCONT)
        deadline = time.monotonic() + 5
        while True:
            actual = cursor()
            if all(abs(a - b) <= 1 for a, b in zip(actual, (211, 211))): break
            assert time.monotonic() < deadline, actual
            time.sleep(.01)
        print("PASS pointer input remains ordered across compositor stall/backpressure", flush=True)
        events = directory / "pointer-events.txt"
        app = subprocess.Popen([str(directory / "pointer-app"), str(events)], stdout=log, stderr=log)
        children.append(app)
        deadline = time.monotonic() + 10
        while not events.exists():
            assert app.poll() is None and time.monotonic() < deadline
            time.sleep(.05)
        time.sleep(.5)
        inject("a", 200, 200)
        for i in range(100): inject("c", 1 + i % 4, 1 + i % 3)
        for i in range(25): inject("s", 1 + i % 4, 1 + i % 3)
        for button in (4, 5):
            inject("b", button, 1); inject("b", button, 0)
        inject("v", 1, 0, "uinput")
        inject("h", -1, 0, "uinput")
        deadline = time.monotonic() + 5
        while len(events.read_text().splitlines()) < 127:
            assert time.monotonic() < deadline, events.read_text()
            time.sleep(.05)
        records = events.read_text().splitlines()
        assert records[:100] == ["button 1 ctrl 1"] * 100, records
        assert records[100:125] == ["wheel ctrl 1"] * 25, records
        assert records[125:] == ["button 8 ctrl 0", "button 16 ctrl 0"], records
        # Scroll fences and text work must never occupy the shared input caller.
        inject("k", 0xA3, 1)
        kwin.send_signal(signal.SIGSTOP)
        try:
            started = time.monotonic()
            assert stalled("w", 120, 0) == "ok"
            assert stalled("t", 0, 0) == "ok"
            assert stalled("x", 219, 219) == "ok"
            assert stalled("k", 0xA3, 0) == "ok"
            elapsed = time.monotonic() - started
            assert elapsed < .1, ("scroll/text delayed subsequent pointer/key submission", elapsed)
        finally:
            kwin.send_signal(signal.SIGCONT)
        inject("b", 1, 1); inject("b", 1, 0)
        deadline = time.monotonic() + 5
        while len(events.read_text().splitlines()) < 129:
            assert time.monotonic() < deadline, events.read_text()
            time.sleep(.02)
        assert events.read_text().splitlines()[127:129] == ["wheel ctrl 1", "button 1 ctrl 0"]
        print(f"PASS stalled scroll/text followed by pointer/key submission in {elapsed*1000:.3f} ms; Ctrl-axis-release order preserved", flush=True)
        # A release that arrives during a stall is still applied afterwards: no stuck modifier.
        assert stalled("k", 0xA3, 1) == "ok"
        kwin.send_signal(signal.SIGSTOP)
        try:
            started = time.monotonic()
            assert stalled("k", 0xA3, 0) == "ok"
            assert time.monotonic() - started < .1
        finally:
            kwin.send_signal(signal.SIGCONT)
        inject("b", 1, 1); inject("b", 1, 0)
        deadline = time.monotonic() + 5
        while len(events.read_text().splitlines()) < 130:
            assert time.monotonic() < deadline, events.read_text()
            time.sleep(.05)
        assert events.read_text().splitlines()[129] == "button 1 ctrl 0", events.read_text()
        print("PASS a key release during a compositor stall is applied after recovery", flush=True)
        # Exercise a text barrier that is actually running on the executor.
        kwin.send_signal(signal.SIGSTOP)
        try:
            assert stalled("t", 0, 0) == "ok"
            time.sleep(.15)
            started = time.monotonic()
            assert stalled("x", 225, 225) == "ok"
            assert stalled("k", 0x41, 0) == "ok"
            elapsed = time.monotonic() - started
            assert elapsed < .1, ("active text barrier blocked pointer submission", elapsed)
        finally:
            kwin.send_signal(signal.SIGCONT)
        inject("a", 225, 225)
        print(f"PASS active text barrier leaves pointer/key submission free ({elapsed*1000:.3f} ms)", flush=True)
        # Kill only this injector's transport, while the private compositor stays alive.
        inject("k", 0xA3, 1)
        inject("b", 1, 1)
        proxy.fail_connections()
        deadline = time.monotonic() + 8
        while "recovered and re-authenticated epoch=2" not in (directory / "input.log").read_text():
            assert time.monotonic() < deadline, (directory / "input.log").read_text()
            time.sleep(.02)
        inject("a", 230, 230)
        inject("b", 1, 1); inject("b", 1, 0)
        deadline = time.monotonic() + 5
        while len(events.read_text().splitlines()) < 132:
            assert time.monotonic() < deadline, events.read_text()
            time.sleep(.02)
        assert events.read_text().splitlines()[-1] == "button 1 ctrl 0", events.read_text()
        assert "operation=" in (directory / "input.log").read_text()
        print("PASS socket failure reconnects/authenticates epoch 2; held Ctrl/button balanced; fresh pointer input works", flush=True)
        # Releases accepted by the client socket but withheld from KWin still
        # need balancing on the new epoch; desired held sets are already empty.
        inject("k", 0xA3, 1)
        inject("b", 1, 1)
        proxy.requests.clear()
        assert stalled("k", 0xA3, 0) == "ok"
        assert stalled("j", 1, 0) == "ok"
        time.sleep(.15)
        proxy.fail_connections()
        deadline = time.monotonic() + 8
        while "recovered and re-authenticated epoch=3" not in (directory / "input.log").read_text():
            assert time.monotonic() < deadline, (directory / "input.log").read_text()
            time.sleep(.02)
        inject("b", 1, 1); inject("b", 1, 0)
        deadline = time.monotonic() + 5
        while len(events.read_text().splitlines()) < 134:
            assert time.monotonic() < deadline, events.read_text()
            time.sleep(.02)
        assert events.read_text().splitlines()[-1] == "button 1 ctrl 0", events.read_text()
        print("PASS unacknowledged key/button releases remain owned across socket failure", flush=True)
        # A barrier has a real deadline. Discard the later ambiguous motion,
        # reconnect, and accept fresh input without a stream restart.
        time.sleep(5)
        kwin.send_signal(signal.SIGSTOP)
        try:
            assert stalled("w", 120, 0) == "ok"
            assert stalled("x", 270, 270) == "ok"
            deadline = time.monotonic() + 4
            while "operation=barrier-timeout" not in (directory / "input.log").read_text():
                assert time.monotonic() < deadline, (directory / "input.log").read_text()
                time.sleep(.02)
        finally:
            kwin.send_signal(signal.SIGCONT)
        deadline = time.monotonic() + 8
        while "recovered and re-authenticated epoch=4" not in (directory / "input.log").read_text():
            assert time.monotonic() < deadline, (directory / "input.log").read_text()
            time.sleep(.02)
        assert cursor() == (230, 230), "stale motion replayed after barrier timeout"
        inject("a", 240, 240)
        assert cursor() == (240, 240)
        print("PASS asynchronous barrier deadline recovers epoch 4 without replaying stale motion", flush=True)
        proxy.close()
        deadline = time.monotonic() + 8
        while "recovery exhausted after 3 attempts" not in (directory / "input.log").read_text():
            assert time.monotonic() < deadline, (directory / "input.log").read_text()
            time.sleep(.02)
        inject("z", 0, 0, "fallback")
        print("PASS three failed reconnects explicitly select uinput for fresh events", flush=True)
        run(str(ROOT / "cmake-build-kwin/tests/test_sunshine"),
            "--gtest_filter=VirtualHidDeviceTest.KwinPlainScrollPreservesValue120AndModifiedScrollUsesTheSharedSource", cwd=directory)
        # Give only this injector a separate session bus with a deliberately
        # slow layout service. Wayland and the receiver keep running normally.
        injector.stdin.close()
        assert injector.wait(timeout=5) == 0
        layout_bus = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address=1"],
                                      stdout=subprocess.PIPE, stderr=log, text=True)
        children.append(layout_bus)
        layout_address = layout_bus.stdout.readline().strip()
        layout_connection = dbus.bus.BusConnection(layout_address)

        class LayoutService(dbus.service.Object):
            def __init__(self):
                self.name = dbus.service.BusName("org.kde.keyboard", layout_connection)
                super().__init__(layout_connection, "/Layouts")
                self.timeout_get = False
                self.timeout_restore = False
                self.entered = threading.Event()
                self.get_calls = 0

            @dbus.service.method("org.kde.KeyboardLayouts", in_signature="", out_signature="u",
                                 async_callbacks=("success", "error"))
            def getLayout(self, success, error):
                self.get_calls += 1
                if self.timeout_get:
                    self.entered.set()
                    GLib.timeout_add(3000, lambda: (success(0), False)[1])
                else:
                    success(0)

            @dbus.service.method("org.kde.KeyboardLayouts", in_signature="u", out_signature="b",
                                 async_callbacks=("success", "error"))
            def setLayout(self, group, success, error):
                if self.timeout_restore:
                    self.entered.set()
                    GLib.timeout_add(3000, lambda: (success(True), False)[1])
                else:
                    success(True)

        layout_service = LayoutService()
        proxy = WaylandProxy(Path(os.environ["XDG_RUNTIME_DIR"]) / "mouse-end-proxy",
                             Path(os.environ["XDG_RUNTIME_DIR"]) / "mouse-test")
        input_env.update(WAYLAND_DISPLAY="mouse-end-proxy", DBUS_SESSION_BUS_ADDRESS=layout_address)
        injector = subprocess.Popen([str(directory / "inject")], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=input_log, text=True, env=input_env)
        children.append(injector)
        for restore in (False, True):
            inject("k", 0xA3, 1)
            original_position = cursor()
            target = 245 + int(restore)
            before = len(events.read_text().splitlines())
            log_start = len((directory / "input.log").read_text())
            layout_service.timeout_get = not restore
            layout_service.timeout_restore = restore
            layout_service.entered.clear()
            assert stalled("t", 0, 0) == "ok"
            assert layout_service.entered.wait(timeout=3), "text never reached layout service"
            started = time.monotonic()
            assert stalled("x", target, target) == "ok"
            assert stalled("k", 0xA3, 0) == "ok"
            assert stalled("j", 1, 1) == "ok"
            assert stalled("j", 1, 0) == "ok"
            assert cursor() == original_position, "pointer overtook pending text"
            assert len(events.read_text().splitlines()) == before, "button overtook pending text"
            deadline = started + 3
            while len(events.read_text().splitlines()) == before:
                assert time.monotonic() < deadline, (directory / "input.log").read_text()
                time.sleep(.02)
            assert events.read_text().splitlines()[before:] == ["button 1 ctrl 0"]
            assert cursor() == (target, target), "text-service failure dropped queued motion"
            assert stalled("p", 0, 0) == "failed", "text failure was not reported to drain"
            recent = (directory / "input.log").read_text()[log_start:]
            assert "KWin text " in recent and "KWin input failure" not in recent and "re-authenticated" not in recent, recent
            print(f"PASS D-Bus {'restore' if restore else 'get'} timeout fails only text; ordered motion/key/button resumes within 3s", flush=True)
        layout_service.timeout_get = layout_service.timeout_restore = False

        # A stream end seals the mailbox before reset completion; the pending
        # scroll action, text, motion and button presses must all be discarded.
        inject("k", 0xA3, 1)
        before = len(events.read_text().splitlines())
        inject("b", 1, 1)
        deadline = time.monotonic() + 2
        while len(events.read_text().splitlines()) == before:
            assert time.monotonic() < deadline
            time.sleep(.01)
        before += 1
        text_calls = layout_service.get_calls
        kwin.send_signal(signal.SIGSTOP)
        try:
            assert stalled("w", 120, 0) == "ok"
            assert stalled("t", 0, 0) == "ok"
            assert stalled("x", 280, 280) == "ok"
            assert stalled("j", 3, 1) == "ok"
            injector.stdin.write("e 0 0\n")
            injector.stdin.flush()
            assert not select.select([injector.stdout], [], [], .15)[0], "reset completed before releases were acknowledged"
        finally:
            kwin.send_signal(signal.SIGCONT)
        assert select.select([injector.stdout], [], [], 3)[0], "stream cleanup did not finish"
        assert injector.stdout.readline().strip() == "ok"
        assert stalled("x", 290, 290) == "failed", "sealed stream accepted new input"
        time.sleep(.1)
        assert cursor() == (246, 246), "old stream moved the restored desktop"
        assert len(events.read_text().splitlines()) == before, events.read_text()
        assert layout_service.get_calls == text_calls, "queued text ran after stream end"
        inject("n", 0, 0)
        inject("b", 1, 1); inject("b", 1, 0)
        deadline = time.monotonic() + 2
        while len(events.read_text().splitlines()) == before:
            assert time.monotonic() < deadline
            time.sleep(.01)
        assert events.read_text().splitlines()[-1] == "button 1 ctrl 0"
        print("PASS stream end cancels queued scroll/text/motion/buttons and awaits acknowledged held-state release", flush=True)

        # Destruction during the reconnect delay must still finish the pending
        # releases on a replacement connection before the destructor returns.
        inject("k", 0xA3, 1)
        before = len(events.read_text().splitlines())
        inject("b", 1, 1)
        deadline = time.monotonic() + 2
        while len(events.read_text().splitlines()) == before:
            assert time.monotonic() < deadline
            time.sleep(.01)
        log_start = len((directory / "input.log").read_text())
        proxy.fail_connections()
        deadline = time.monotonic() + 2
        while "KWin input failure" not in (directory / "input.log").read_text()[log_start:]:
            assert time.monotonic() < deadline
            time.sleep(.005)
        assert stalled("d", 0, 0) == "ok"
        inject("n", 0, 0)
        before = len(events.read_text().splitlines())
        inject("b", 1, 1); inject("b", 1, 0)
        deadline = time.monotonic() + 2
        while len(events.read_text().splitlines()) == before:
            assert time.monotonic() < deadline
            time.sleep(.01)
        assert events.read_text().splitlines()[before:] == ["button 1 ctrl 0"]
        print("PASS destruction during recovery balances held Ctrl/button before returning", flush=True)
        inject("k", 0xA3, 1)
        inject("b", 1, 1)
        log_start = len((directory / "input.log").read_text())
        proxy.close()
        assert stalled("d", 0, 0) == "ok"
        recent = (directory / "input.log").read_text()[log_start:]
        assert "fallback-release key 97" in recent and "fallback-release button 272" in recent, recent
        print("PASS exhausted shutdown recovery hands pending key/button releases to fallback (recorded only; no shared seat)", flush=True)
        print("PASS 100 delayed Ctrl-clicks, 25 Ctrl-scrolls, side/extra buttons, plain value120 routing", flush=True)
        print("PASS: real Sunshine packet mapping → production shared source → private KWin cursor; no shared-seat events", flush=True)
        return 0
    finally:
        for child in reversed(children):
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait(timeout=5)
        if "proxy" in locals():
            proxy.close()
        loop.quit()
        dispatch.join(timeout=5)
        for log in logs:
            log.close()
        if os.environ.get("SUNSHINE_TEST_ARTIFACTS_DIR"):
            destination = Path(os.environ["SUNSHINE_TEST_ARTIFACTS_DIR"])
            destination.mkdir(parents=True, exist_ok=True)
            for name in ("input.log", "pointer-events.txt", "kwin.log"):
                if (directory / name).exists():
                    shutil.copy2(directory / name, destination / name)


if __name__ == "__main__":
    sys.exit(inner() if "--inner" in sys.argv else outer())
