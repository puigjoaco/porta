#!/usr/bin/python3
"""Late-login capture regression; all buses, sockets, layouts and frames are private.

Uses a synthetic physical fallback, then real KWin/PipeWire/Plasma promotion
through video::capture's encoder drain/reinit path. Never opens real KMS/input.
"""
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import signal
import resource
import socket
import subprocess
import sys
import tempfile
import time

from nested_session import activity_manager_command, private_bus_command

ROOT = Path(__file__).resolve().parents[3]
BUILD = Path(os.environ.get("SUNSHINE_TEST_BUILD_DIR", ROOT / "cmake-build-kwin"))


def check_readiness_script():
    """Execute the production Plasma predicate with active and saved inactive panels."""
    from PyQt6.QtCore import QCoreApplication
    from PyQt6.QtQml import QJSEngine
    app = QCoreApplication([])
    source = (ROOT / "src/platform/linux/kwingrab.cpp").read_text()
    body = source.split("const char *script =", 1)[1].split("g_autoptr(GVariant) reply", 1)[0]
    script = "".join(json.loads(token) for token in re.findall(r'"(?:\\.|[^"\\])*"', body))
    cases = (
        ("active panel", [0], [0], "true"),
        ("saved inactive panel", [0], [0, -1], "true"),
        ("only inactive panels", [0], [-1], "true"),
        ("panel-less desktop", [0], [], "true"),
        ("unroutable active panel", [0], [1], "false"),
        ("desktop not ready", [], [], "false"),
    )
    for label, desktops, panels, expected in cases:
        engine = QJSEngine()
        engine.evaluate("var result=null; function print(value){result=value;} var screenCount=1;"
                        "function screenGeometry(screen){return {width:1920};}"
                        "function desktops(){return " + json.dumps([{"screen": s} for s in desktops]) + ";}"
                        "function panels(){return " + json.dumps([{"screen": s} for s in panels]) + ";}")
        evaluation = engine.evaluate(script)
        assert not evaluation.isError(), evaluation.toString()
        actual = engine.evaluate("result").toString()
        assert actual == expected, (label, actual, expected)
        print("PASS readiness:", label, flush=True)
        del engine
    del app


def wait(predicate, timeout=15):
    """Bound fixture synchronization without guessing compositor startup time."""
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        result = predicate()
        if result:
            return result
        time.sleep(.02)
    raise RuntimeError("Private recovery fixture readiness timeout")


def inner(mode):
    """Start capture before socket, bus owner and shell, in that order."""
    import dbus
    directory = Path(os.environ["RECOVERY_ROOT"])
    runtime = Path(os.environ["XDG_RUNTIME_DIR"])
    assert "/sunshine-exclusive-" in str(runtime)
    children = []
    logs = []
    bus = dbus.SessionBus()
    assert set(bus.list_activatable_names()) == {"org.freedesktop.DBus"}

    def start(name, args, env=None):
        log = (directory / (name + ".log")).open("w")
        logs.append(log)
        child = subprocess.Popen(args, stdout=log, stderr=log, start_new_session=True, cwd=directory, env=env)
        children.append(child)
        print(f"RECOVERY_PROCESS mode={mode} name={name} pid={child.pid}", flush=True)
        return child

    def run(*args):
        return subprocess.run(args, check=True, capture_output=True, text=True, timeout=10).stdout.strip()

    def outputs():
        return json.loads(run("kscreen-doctor", "-j"))["outputs"]

    def plasma():
        return json.loads(run("qdbus6", "org.kde.plasmashell", "/PlasmaShell", "org.kde.PlasmaShell.evaluateScript",
                              "print(JSON.stringify({desktops:desktops().map(function(d){return {id:d.id,screen:d.screen};}),panels:panels().map(function(p){return {id:p.id,screen:p.screen,height:p.height};})}));"))

    try:
        capture_env = os.environ.copy()
        if os.environ.get("SUNSHINE_TEST_RECOVERY_WAYLAND_ALIAS") == "1":
            # The production supervisor publishes this private name after
            # verification. Exercise the same symlink with an initially absent
            # endpoint, then the real KWin socket, without restarting capture.
            spec = importlib.util.spec_from_file_location("porta_host", ROOT / "src_assets/linux/porta/porta_host.py")
            porta = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(porta)
            alias = runtime / "porta/host/wayland"
            porta.publish_wayland_alias(alias, runtime / os.environ["WAYLAND_DISPLAY"])
            capture_env["WAYLAND_DISPLAY"] = str(alias)
            print("RECOVERY_ALIAS enabled (production publisher; capture PID remains unchanged)", flush=True)
        hung_sockets = []
        if mode == "cancel":
            # Authentication never replies. GCancellable must interrupt the
            # off-thread D-Bus connect rather than delaying stream shutdown.
            for name in ("exclusive-test", "hung-bus"):
                endpoint = socket.socket(socket.AF_UNIX)
                endpoint.bind(str(runtime / name))
                endpoint.listen()
                hung_sockets.append(endpoint)
            capture_env["DBUS_SESSION_BUS_ADDRESS"] = "unix:path=" + str(runtime / "hung-bus")
        capture = start("capture", [str(BUILD / "tests/test_sunshine"), "--gtest_filter=KwinRecoveryNestedTest.*"], capture_env)
        wait(lambda: (runtime / "fallback-ready").exists())
        if mode not in ("absent", "cancel"):
            # A user's socket may precede D-Bus registration. This socket speaks
            # no Wayland protocol: promotion must not contact it while owner absent.
            early_socket = socket.socket(socket.AF_UNIX)
            early_socket.bind(str(runtime / "exclusive-test"))
            early_socket.listen()
            (runtime / "socket-only").touch()
            wait(lambda: (runtime / "socket-observed").exists())
            (runtime / "socket-only").unlink()
            early_socket.close()
            (runtime / "exclusive-test").unlink()
            start("pipewire", ["pipewire"])
            start("wireplumber", ["wireplumber", "--profile", "policy"])
            start("kwin", ["kwin_wayland", "--virtual", "--width", "2560", "--height", "1080", "--output-count", "2",
                           "--socket", "exclusive-test", "--no-lockscreen", "--no-kactivities"])
            wait(lambda: (runtime / "exclusive-test").is_socket() and bus.name_has_owner("org.kde.KWin"))
            original = outputs()
            (directory / "original.json").write_text(json.dumps(original, indent=2))
            (runtime / "kwin-ready").touch()
            wait(lambda: (runtime / "shell-observed").exists())
            (runtime / "kwin-ready").unlink()
            pattern = directory / "pattern.py"
            pattern.write_text("""from PyQt6.QtWidgets import QApplication,QWidget
from PyQt6.QtGui import QPainter,QColor,QFont
from PyQt6.QtCore import Qt
from pathlib import Path
import os
class Pattern(QWidget):
 def paintEvent(self,event):
  p=QPainter(self);p.fillRect(self.rect(),QColor('#25364b'));p.setPen(QColor('white'));p.setFont(QFont('sans',28));p.drawText(self.rect(),0x84,'Native 2880 x 1800 / scale 150%')
  w,h=self.width(),self.height()
  for x,y,c in ((0,0,'red'),(w-70,0,'lime'),(0,h-70,'blue'),(w-70,h-70,'yellow')):p.fillRect(x,y,70,70,QColor(c))
  for x,y,rw,rh in ((0,0,w,5),(0,h-5,w,5),(0,0,5,h),(w-5,0,5,h)):p.fillRect(x,y,rw,rh,QColor('magenta'))
  p.end();Path(os.environ['XDG_RUNTIME_DIR'],'pattern-ready').touch()
app=QApplication([]);w=Pattern();w.setWindowTitle('recovery-pattern');w.setWindowFlag(Qt.WindowType.WindowStaysOnTopHint);w.showFullScreen();app.exec()
""")
            start("pattern", [sys.executable, str(pattern)])
            wait(lambda: (runtime / "pattern-ready").exists())
            # Real shell delayed until fallback frames prove KWin alone is insufficient.
            start("activities", activity_manager_command())
            wait(lambda: bus.name_has_owner("org.kde.ActivityManager"))
            start("plasmashell", ["plasmashell", "--no-respawn"])
            wait(lambda: bus.name_has_owner("org.kde.plasmashell"))
        assert capture.wait(timeout=35) == 0, (directory / "capture.log").read_text()
        print((directory / "recovery.log").read_text(), end="", flush=True)
        if mode not in ("absent", "cancel"):
            final = wait(lambda: outputs() if not any(o["name"].startswith("Virtual-Porta-") for o in outputs()) else None)
            spec = importlib.util.spec_from_file_location("exclusive", ROOT / "src_assets/linux/assets/kwin-exclusive.py")
            helper = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(helper)
            assert helper.restored(helper.snapshot_outputs(original), final)
            assert not (Path(os.environ["XDG_STATE_HOME"]) / "porta/kwin-exclusive.json").exists()
            if mode in ("success", "sync"):
                snapshot = json.loads((directory / "recovery-original.json").read_text())
                restored_plasma = helper.plasma_snapshot(snapshot["outputs"])
                for kind in ("desktops", "panels"):
                    saved = sorted(snapshot["plasma"][kind], key=lambda row: row["id"])
                    saved_ids = {row["id"] for row in saved}
                    actual = restored_plasma[kind]
                    if kind == "panels":
                        # First-run Plasma may create its default panel after the
                        # snapshot. Preserve new panels and exactly restore saved ones.
                        actual = [row for row in actual if row["id"] in saved_ids]
                    assert sorted(actual, key=lambda row: row["id"]) == saved, (kind, restored_plasma, snapshot["plasma"])
                # Active panels created later must also map back to physical outputs.
                active_panels = [p for p in plasma()["panels"] if p["screen"] >= 0]
                assert {p["id"] for p in active_panels} == {p["id"] for p in restored_plasma["panels"]}
                (directory / "restored-plasma.json").write_text(json.dumps(restored_plasma, indent=2))
            (directory / "final.json").write_text(json.dumps(final, indent=2))
        if mode in ("success", "sync"):
            frame = runtime / "recovery-idr.h264"
            run("ffmpeg", "-v", "error", "-i", str(frame), "-frames:v", "1", str(directory / "recovery.png"))
            (directory / "frame.json").write_text(run("ffprobe", "-v", "error", "-show_entries", "frame=key_frame,width,height", "-of", "json", str(frame)))
    finally:
        for endpoint in locals().get("hung_sockets", []):
            endpoint.close()
        for child in reversed(children):
            try:
                os.killpg(child.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
        for child in reversed(children):
            try:
                child.wait(timeout=5)
            except subprocess.TimeoutExpired:
                os.killpg(child.pid, signal.SIGKILL)
                child.wait(timeout=5)
        for log in logs:
            log.close()


def outer():
    """Run each lifetime in a fresh private bus/runtime and retain only evidence."""
    check_readiness_script()
    artifacts = Path(os.environ["SUNSHINE_TEST_ARTIFACTS_DIR"])
    for mode in os.environ.get("SUNSHINE_TEST_RECOVERY_MODES", "absent,cancel,failed,success,sync").split(","):
        with tempfile.TemporaryDirectory(prefix="sunshine-exclusive-recovery-") as folder:
            directory = Path(folder)
            env = os.environ.copy()
            for name in ("DISPLAY", "SESSION_MANAGER", "DBUS_SESSION_BUS_ADDRESS", "DBUS_STARTER_ADDRESS", "DBUS_STARTER_BUS_TYPE", "PIPEWIRE_REMOTE", "PIPEWIRE_RUNTIME_DIR", "PULSE_RUNTIME_PATH", "PULSE_SERVER", "PORTA_HOST_STATE_DIR"):
                env.pop(name, None)
            for name in ("RUNTIME", "CONFIG", "DATA", "STATE", "CACHE"):
                path = directory / name.lower()
                path.mkdir(mode=0o700)
                env[f"XDG_{name}_DIR" if name == "RUNTIME" else f"XDG_{name}_HOME"] = str(path)
            autostart = directory / "config/autostart"
            autostart.mkdir()
            for desktop in ("org.kde.plasma-welcome.desktop", "org.kde.discover.notifier.desktop", "org.kde.kdeconnect.daemon.desktop", "org.kde.kdeconnect.nonplasma.desktop"):
                (autostart / desktop).write_text("[Desktop Entry]\nType=Application\nHidden=true\n")
            env.update(RECOVERY_ROOT=folder, SUNSHINE_TEST_KWIN_RECOVERY=mode, SUNSHINE_SKIP_CONFIG_MIGRATION="1",
                       WAYLAND_DISPLAY="exclusive-test", QT_QPA_PLATFORM="wayland", QT_QUICK_BACKEND="software",
                       KWIN_WAYLAND_NO_PERMISSION_CHECKS="1", KWIN_COMPOSE="O2", QT_NO_XDG_DESKTOP_PORTAL="1", XDG_CURRENT_DESKTOP="KDE",
                       GCOV_PREFIX=str(directory / "gcov"), EGL_PLATFORM="surfaceless")
            process = subprocess.Popen(private_bus_command(directory) + [sys.executable, str(__file__), "--inner", mode], env=env, start_new_session=True)
            try:
                assert process.wait(timeout=60) == 0, mode
            finally:
                try:
                    os.killpg(process.pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass
                destination = artifacts / mode
                destination.mkdir(parents=True, exist_ok=True)
                for path in directory.iterdir():
                    if path.is_file():
                        shutil.copy2(path, destination / path.name)
                for path in (directory / "runtime").glob("*.h264"):
                    shutil.copy2(path, destination / path.name)


if __name__ == "__main__":
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    if len(sys.argv) > 1 and sys.argv[1] == "--readiness-script":
        check_readiness_script()
    elif len(sys.argv) > 1 and sys.argv[1] == "--inner":
        inner(sys.argv[2])
    else:
        outer()
