#!/usr/bin/python3
"""Exercise the real guardian inside headless KWin; never inherits desktop sockets.

Usage: ~/.local/bin/heavy python3 tests/integration/linux/kwin_exclusive_nested.py [--effects-only]
Use --window-fit-only for the phone window regression (including installed Chromium).
SUNSHINE_TEST_NO_REPLICATION=1 exercises its window-routing fallback.
All configuration, D-Bus, Wayland, PipeWire, windows and process groups are private.
"""
import importlib.util
import json
import os
from pathlib import Path
import signal
import resource
import shutil
import subprocess
import sys
import tempfile
import time

from nested_session import activity_manager_command, private_bus_command

ROOT = Path(__file__).resolve().parents[3]
BUILD = Path(os.environ.get("SUNSHINE_TEST_BUILD_DIR", str(ROOT / "cmake-build-kwin")))
HELPER = ROOT / "src_assets/linux/assets/kwin-exclusive.py"


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True, timeout=15).stdout.strip()


def wait(predicate, description, timeout=10):
    end = time.monotonic() + timeout
    last = None
    while time.monotonic() < end:
        try:
            result = predicate()
            if result:
                return result
        except Exception as error:
            last = error
        time.sleep(.05)
    raise RuntimeError(f"Timeout: {description}: {last}")


def outer():
    """Re-exec in a private bus and remove only this test's process group/state."""
    with tempfile.TemporaryDirectory(prefix="sunshine-exclusive-") as directory:
        env = os.environ.copy()
        for key in ("DISPLAY", "SESSION_MANAGER", "DBUS_SESSION_BUS_ADDRESS", "DBUS_STARTER_ADDRESS", "DBUS_STARTER_BUS_TYPE", "PIPEWIRE_REMOTE",
                    "PIPEWIRE_RUNTIME_DIR", "PULSE_SERVER", "PULSE_RUNTIME_PATH", "PORTA_HOST_STATE_DIR"):
            env.pop(key, None)
        for name in ("RUNTIME", "CONFIG", "DATA", "STATE", "CACHE"):
            path = Path(directory) / name.lower()
            path.mkdir(mode=0o700)
            env[f"XDG_{name}_DIR" if name == "RUNTIME" else f"XDG_{name}_HOME"] = str(path)
        env.update(WAYLAND_DISPLAY="exclusive-test", QT_QPA_PLATFORM="wayland", QT_QUICK_BACKEND="software",
                   KWIN_WAYLAND_NO_PERMISSION_CHECKS="1", KWIN_COMPOSE="O2", QT_NO_XDG_DESKTOP_PORTAL="1", KDE_DEBUG="1", XDG_CURRENT_DESKTOP="KDE", EXCLUSIVE_TEST_ROOT=directory)
        env["GCOV_PREFIX"] = str(Path(directory) / "gcov")
        flags = [flag for flag in ("--effects-only", "--window-fit-only") if flag in sys.argv]
        process = subprocess.Popen(private_bus_command(directory) + [sys.executable, str(__file__), "--inner", *flags], env=env, start_new_session=True)
        try:
            status = process.wait(timeout=180)
            print("Nested session exit:", status, flush=True)
            return status
        finally:
            try:
                os.killpg(process.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
            artifacts = os.environ.get("SUNSHINE_TEST_ARTIFACTS_DIR")
            if artifacts:
                destination = Path(artifacts)
                destination.mkdir(parents=True, exist_ok=True)
                for source in list(Path(directory).glob("*.log")) + list((Path(directory) / "runtime").glob("resize-idr-*.h264")):
                    shutil.copy2(source, destination / source.name)
                for source in (Path(directory) / "state/porta").glob("*.json"):
                    shutil.copy2(source, destination / ("retained-" + source.name))


def inner():
    """Use actual KScreen, scripting, Wayland windows and EOF crash recovery."""
    assert "/sunshine-exclusive-" in os.environ["XDG_RUNTIME_DIR"]
    directory = Path(os.environ["EXCLUSIVE_TEST_ROOT"])
    global HELPER
    source_helper = HELPER
    HELPER = directory / "kwin-exclusive.py"
    shutil.copy2(source_helper, HELPER)
    shutil.copy2(BUILD / "porta-kwin-output", directory / "porta-kwin-output")
    children = []
    groups = set()
    logs = []

    def start(name, args):
        log = (directory / (name + ".log")).open("w")
        logs.append(log)
        process = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=log, stderr=log, text=True, start_new_session=True)
        groups.add(process.pid)
        children.append(process)
        print(f"NESTED_PROCESS name={name} pid={process.pid}", flush=True)
        return process

    spec = importlib.util.spec_from_file_location("exclusive", HELPER)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)

    def state():
        socket = Path(os.environ["XDG_RUNTIME_DIR"]) / "exclusive-test"
        if not socket.is_socket() or not bus.name_has_owner("org.kde.KWin"):
            raise RuntimeError("Private KWin is not ready; refusing to launch Qt display tools")
        return json.loads(run("kscreen-doctor", "-j"))["outputs"]

    def guardian():
        log = (directory / "guardian.log").open("a")
        logs.append(log)
        p = subprocess.Popen([sys.executable, str(HELPER), "watch"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, text=True)
        children.append(p)
        print(f"NESTED_PROCESS name=guardian pid={p.pid}", flush=True)
        return p

    def plasma():
        return json.loads(run("qdbus6", "org.kde.plasmashell", "/PlasmaShell", "org.kde.PlasmaShell.evaluateScript",
                              "print(JSON.stringify({heights:panels().map(function(p){return p.height;}).sort(),panels:panels().map(function(p){return p.screen;}).filter(function(s){return s>=0;}).sort(),desktops:desktops().map(function(d){return d.screen;}).filter(function(s){return s>=0;}).sort()}));"))

    def plasma_exclusive():
        actual = plasma()
        # Inactive containments have screen=-1 and are excluded by plasma().
        return len(actual["desktops"]) == 1 and actual["panels"] and all(s == actual["desktops"][0] for s in actual["panels"])

    def mirrors(name):
        actual = state()
        target = next(o for o in actual if o["name"] == name)
        originals = [o for o in actual if not module.owned(o)]
        assert all(o["enabled"] for o in actual), "A physical connector was disabled"
        by_name = {o["name"]: o for o in saved}
        for output in originals:
            assert module.mode_of(output)["size"] == by_name[output["name"]]["mode"]["size"]
            assert output["scale"] == by_name[output["name"]]["scale"]
        return target["priority"] == 1 and all(o.get("replicationSource", 0) == target["id"] for o in originals)

    def command(p, request, ok=True):
        import select
        started = time.monotonic()
        p.stdin.write(json.dumps(request) + "\n")
        p.stdin.flush()
        assert select.select([p.stdout], [], [], 35)[0], "guardian response timeout"
        line = p.stdout.readline()
        assert line, (directory / "guardian.log").read_text()
        response = json.loads(line)
        print(json.dumps({"action": request["action"], "ok": response["ok"], "elapsed_ms": round((time.monotonic()-started)*1000, 1)}), flush=True)
        assert response["ok"] is ok, (directory / "guardian.log").read_text()

    def stateful_rectangles(label, change=""):
        """Sample real frame rectangles after a private KWin state transition."""
        path = directory / (label + ".js")
        marker = "SUNSHINE_TEST_" + label + "="
        path.write_text("""
var windows=workspace.stackingOrder.filter(function(w){return /exclusive-test-[23]$/.test(w.caption);});
""" + change + """
var timer=new QTimer();timer.interval=150;timer.timeout.connect(function(){
    timer.stop();var rows={};windows.forEach(function(w){var g=w.frameGeometry;
        rows[w.caption]={x:g.x,y:g.y,width:g.width,height:g.height};
    });print(""" + json.dumps(marker) + "+JSON.stringify(rows));});timer.start();")
        index = run("qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.loadScript", str(path), label)
        run("qdbus6", "org.kde.KWin", "/Scripting/Script" + index, "org.kde.kwin.Script.run")
        line = wait(lambda: next((line.split(marker, 1)[1] for line in (directory / "kwin.log").read_text().splitlines()
                                  if marker in line), None), label)
        run("qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.unloadScript", label)
        return json.loads(line)

    def window_fit():
        """Verify actual Wayland configure/state acknowledgements through rotation."""
        if os.environ.get("SUNSHINE_TEST_NO_REPLICATION") == "1":
            (directory / "porta-kwin-output").unlink()
        saved_outputs = module.snapshot_outputs(state())
        start("activities", activity_manager_command())
        wait(lambda: bus.name_has_owner("org.kde.ActivityManager"), "private activity manager")
        start("plasmashell", ["plasmashell", "--no-respawn"])
        wait(lambda: bus.name_has_owner("org.kde.plasmashell"), "private Plasma shell")
        wait(lambda: plasma()["panels"], "private Plasma panels initialized")
        run("qdbus6", "org.kde.plasmashell", "/PlasmaShell", "org.kde.PlasmaShell.evaluateScript",
            "panels().forEach(function(p){p.height=44;});")
        plasma_original = wait(lambda: plasma() if len(plasma()["desktops"]) == 2 else None, "private desktops initialized")
        app = directory / "fit-windows.py"
        app.write_text('''from pathlib import Path
from PyQt6.QtCore import QTimer
from PyQt6.QtWidgets import QApplication, QWidget
app=QApplication([])
windows=[]
for i in range(3):
 w=QWidget();w.setWindowTitle("phone-fit-"+str(i));w.resize(1100,800);w.show();windows.append(w)
def late_resize():
 if Path(''' + repr(str(directory / "late-resize")) + ''').exists():
  timer.stop();windows[0].resize(1100,800)
timer=QTimer();timer.timeout.connect(late_resize);timer.start(50)
app.exec()
''')
        start("fit-windows", [sys.executable, str(app)])
        chrome = shutil.which("google-chrome") or shutil.which("chromium")
        if chrome:
            start("fit-chromium", [chrome, "--no-sandbox", "--disable-gpu", "--no-first-run", "--no-default-browser-check",
                                   "--password-store=basic", "--ozone-platform=wayland", "--user-data-dir=" + str(directory / "chrome-fit"),
                                   "--app=data:text/html,<title>phone-fit-chromium</title>"])
        print("NESTED_FIT chromium=" + str(bool(chrome)), flush=True)
        serial = 0

        def sample(change=""):
            nonlocal serial
            serial += 1
            label = "phone-fit-" + str(serial)
            path = directory / (label + ".js")
            marker = "PHONE_FIT_" + str(serial) + "="
            path.write_text('''
var clients=windows().filter(function(w){return w.caption.indexOf('phone-fit-')===0;});
''' + change + '''
var timer=new QTimer();timer.interval=120;timer.timeout.connect(function(){
 timer.stop();print(''' + json.dumps(marker) + '''+JSON.stringify(clients.map(function(w){
 return {id:String(w.internalId),output:w.output.name,geometry:rect(w.frameGeometry),
 maximized:Number(w.maximizeMode),minimized:w.minimized,fullscreen:w.fullScreen,
 area:rect(workspace.clientArea(KWin.MaximizeArea,w))};})));});timer.start();
''')
            path.write_text(module.COMMON_SCRIPT + path.read_text())
            index = run("qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.loadScript", str(path), label)
            try:
                run("qdbus6", "org.kde.KWin", "/Scripting/Script" + index, "org.kde.kwin.Script.run")
                line = wait(lambda: next((line.split(marker, 1)[1] for line in (directory / "kwin.log").read_text().splitlines()
                                         if marker in line), None), label)
                return json.loads(line)
            finally:
                run("qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.unloadScript", label)

        wait(lambda: len(sample()) == (4 if chrome else 3), "fit clients mapped")
        sample("""
clients.forEach(function(w,i){
 workspace.sendClientToScreen(w,workspace.screens[i%2]);
 w.frameGeometry={x:i%2 ? 1500 : 100,y:100,width:w.caption==='phone-fit-0' ? 600 : 1100,height:800};
 if(w.caption==='phone-fit-1') w.setMaximize(true,true);
 if(w.caption==='phone-fit-2') w.minimized=true;
});
""")
        before = sample()
        print("NESTED_FIT originals=" + json.dumps(before), flush=True)
        p = guardian()
        command(p, {"action": "prepare"})
        snapshot = Path(os.environ["XDG_STATE_HOME"]) / "porta/kwin-exclusive.json"
        originals = json.loads(snapshot.read_text())["windows"]

        def fitted(name, width, height, label):
            last = None
            def check():
                nonlocal last
                last = sample()
                return last and all(w["minimized"] or (w["output"] == name and w["maximized"] == 3 and
                    w["geometry"]["x"] >= 0 and w["geometry"]["y"] >= 0 and
                    w["geometry"]["x"] + w["geometry"]["width"] <= width+1 and
                    w["geometry"]["y"] + w["geometry"]["height"] <= height+1 and
                    all(abs(w["geometry"][key] - w["area"][key]) < 1 for key in ("x", "y", "width", "height"))) for w in last)
            try:
                wait(check, label, timeout=5)
            finally:
                print("NESTED_FIT " + label + "=" + json.dumps(last), flush=True)

        first = start("fit-portrait", [str(directory / "owner"), "Porta-fit-1", "1440", "3120"])
        target = wait(lambda: next((o for o in state() if o["name"] == "Virtual-Porta-fit-1"), None), "portrait output")
        run("kscreen-doctor", f"output.{target['id']}.scale.2")
        command(p, {"action": "enter", "output": target["name"]})
        # A late client restore request arrives after the old three-fit-sample
        # routing pass finished. A normal-state clamp no longer protects it.
        time.sleep(.8)
        print("NESTED_FIT initial=" + json.dumps(sample()), flush=True)
        (directory / "late-resize").touch()
        time.sleep(.2)
        fitted(target["name"], 720, 1560, "connect")
        run("kscreen-doctor", f"output.{target['id']}.addCustomMode.3120.1440.60000.reduced")
        target = next(o for o in state() if o["name"] == target["name"])
        landscape = next(m["id"] for m in target["modes"] if m["size"] == {"width": 3120, "height": 1440})
        run("kscreen-doctor", f"output.{target['id']}.mode.{landscape}")
        command(p, {"action": "resize", "output": target["name"]})
        fitted(target["name"], 1560, 720, "rotation")
        second = start("fit-recreated", [str(directory / "owner"), "Porta-fit-2", "1440", "3120"])
        target = wait(lambda: next((o for o in state() if o["name"] == "Virtual-Porta-fit-2"), None), "recreated portrait output")
        run("kscreen-doctor", f"output.{target['id']}.scale.2")
        first.stdin.close();first.wait(timeout=5)
        command(p, {"action": "enter", "output": target["name"]})
        fitted(target["name"], 720, 1560, "recreated")
        assert json.loads(snapshot.read_text())["windows"] == originals
        command(p, {"action": "restore-outputs"})
        second.stdin.close();second.wait(timeout=5)
        command(p, {"action": "restore"})
        after = sample()
        print("NESTED_FIT restored=" + json.dumps(after), flush=True)
        assert sorted(after, key=lambda w:w["id"]) == sorted(before, key=lambda w:w["id"]), (before, after)
        assert module.restored(saved_outputs, state()) and plasma() == plasma_original and not snapshot.exists()
        p.stdin.close();assert p.wait(timeout=10) == 0
        print("PASS: normal Qt and Chromium windows maximize on connect, resize and recreation; exact original geometry/state restored", flush=True)

    try:
        run("cc", "-o", str(directory / "owner"), str(Path(__file__).with_name("kwin_virtual_owner.c")),
            "-I" + str(BUILD / "generated-src"), str(BUILD / "generated-src/zkde-screencast-unstable-v1.c"), "-lwayland-client")
        start("pipewire", ["pipewire"])
        compositor = start("kwin", ["kwin_wayland", "--virtual", "--width", "1280", "--height", "900", "--output-count", "2", "--socket", "exclusive-test", "--no-lockscreen", "--no-kactivities"])
        import dbus
        bus = dbus.SessionBus()
        assert set(bus.list_activatable_names()) == {"org.freedesktop.DBus"}
        wait(lambda: (Path(os.environ["XDG_RUNTIME_DIR"]) / "exclusive-test").is_socket() and bus.name_has_owner("org.kde.KWin"), "private Wayland socket and KWin D-Bus ready")
        wait(lambda: len(state()) == 2, "two private outputs")
        if "--window-fit-only" in sys.argv:
            window_fit()
            return 0
        # Effects use only the private bus/config and do not require Plasma or
        # a virtual output. Exercise every selected effect this KWin can load;
        # some versions no longer provide backgroundcontrast.
        def effects_loaded():
            return {name: module.effect_call("isEffectLoaded", name) == "true" for name in module.REDUCED_EFFECTS}

        for name in module.REDUCED_EFFECTS:
            module.effect_call("loadEffect", name)
        initial_effects = effects_loaded()
        assert initial_effects["blur"], "Private compositor cannot load blur"
        print("NESTED_EFFECTS baseline=" + json.dumps(initial_effects), flush=True)
        effects_path = Path(os.environ["XDG_STATE_HOME"]) / "porta/kwin-effects.json"
        p = guardian()
        command(p, {"action": "effects", "sessions": 1, "enabled": False})
        assert effects_loaded() == initial_effects and not effects_path.exists()
        command(p, {"action": "effects", "sessions": 1, "enabled": True})
        assert not any(effects_loaded().values())
        before = effects_path.read_bytes()
        command(p, {"action": "effects", "sessions": 2, "enabled": True})
        command(p, {"action": "effects", "sessions": 1, "enabled": True})
        assert effects_path.read_bytes() == before and not any(effects_loaded().values())
        command(p, {"action": "restore"})  # Display reinit cannot release stream effects.
        assert not any(effects_loaded().values())
        command(p, {"action": "effects", "sessions": 0, "enabled": True})
        assert effects_loaded() == initial_effects and not effects_path.exists()
        print("PASS: real Effects API, option off, concurrent streams, display reinit and last-stream restore", flush=True)
        command(p, {"action": "effects", "sessions": 1, "enabled": True})
        p.stdin.close()
        assert p.wait(timeout=15) == 0
        assert effects_loaded() == initial_effects and not effects_path.exists()
        print("PASS: EOF restores effects without a display snapshot", flush=True)
        p = guardian()
        command(p, {"action": "effects", "sessions": 1, "enabled": True})
        p.kill()
        p.wait(timeout=5)
        p.stdin.close()
        run(sys.executable, str(HELPER), "restore")
        assert effects_loaded() == initial_effects and not effects_path.exists()
        print("PASS: ExecStopPost restores killed guardian's effect-only record", flush=True)
        p = guardian()
        command(p, {"action": "effects", "sessions": 1, "enabled": True})
        p.kill()
        p.wait(timeout=5)
        p.stdin.close()
        p = guardian()
        command(p, {"action": "effects", "sessions": 1, "enabled": False})
        assert effects_loaded() == initial_effects and not effects_path.exists()
        print("PASS: next startup restores stale effects even when option is now off", flush=True)
        command(p, {"action": "effects", "sessions": 1, "enabled": True})
        # These tools write only the fixture's private XDG_CONFIG_HOME.
        run("kwriteconfig6", "--file", "kwinrc", "--group", "Plugins", "--key", "blurEnabled", "false")
        if initial_effects["backgroundcontrast"]:
            module.effect_call("loadEffect", "backgroundcontrast")  # User re-enabled it themselves.
        command(p, {"action": "effects", "sessions": 0, "enabled": True})
        assert effects_loaded() == dict(initial_effects, blur=False)
        run("kwriteconfig6", "--file", "kwinrc", "--group", "Plugins", "--key", "blurEnabled", "--delete")
        module.effect_call("loadEffect", "blur")
        command(p, {"action": "effects", "sessions": 1, "enabled": True})
        run(sys.executable, str(HELPER), "restore")
        p.wait(timeout=15)
        p.stdin.close()
        assert effects_loaded() == initial_effects and not effects_path.exists()
        print("PASS: user changes respected and manual restore forwards effect-only ownership", flush=True)
        env = os.environ.copy()
        env.update(SUNSHINE_TEST_KWIN_EFFECTS="1", SUNSHINE_SKIP_CONFIG_MIGRATION="1")
        result = subprocess.run([str(BUILD / "tests/test_sunshine"), "--gtest_filter=KwinEffectsNestedTest.*"],
                                env=env, cwd=directory, capture_output=True, text=True, timeout=45)
        (directory / "native-effects.log").write_text(result.stdout + result.stderr)
        assert result.returncode == 0 and "[       OK ]" in result.stdout, result.stdout + result.stderr
        assert effects_loaded() == initial_effects and not effects_path.exists()
        print("PASS: native C++ all-client stream counter, concurrency and option off", flush=True)
        if "--effects-only" in sys.argv:
            return 0
        original = state()
        # Unequal layout, fractional scale and reversed primary exercise exact restore.
        run("kscreen-doctor", f"output.{original[0]['id']}.position.0,100", f"output.{original[1]['id']}.position.1280,0", f"output.{original[1]['id']}.scale.1.25", f"output.{original[1]['id']}.priority.1")
        original = state()
        saved = module.snapshot_outputs(original)
        start("activities", activity_manager_command())
        wait(lambda: bus.name_has_owner("org.kde.ActivityManager"), "private activity manager")
        start("plasmashell", ["plasmashell", "--no-respawn"])
        wait(lambda: bus.name_has_owner("org.kde.plasmashell"), "private Plasma shell")
        wait(lambda: plasma()["panels"], "default Plasma panel initialized")
        run("qdbus6", "org.kde.plasmashell", "/PlasmaShell", "org.kde.PlasmaShell.evaluateScript",
            "if(panels().length===0){var p=new Panel; p.location='bottom'; p.addWidget('org.kde.plasma.icontasks');}panels().forEach(function(p){p.height=44;});")
        plasma_before = wait(lambda: plasma() if len(plasma()["desktops"]) == 2 and plasma()["panels"] else None, "two desktops and panel")
        app = directory / "windows.py"
        # Explicit fixture damage keeps capture/encoder membership checks
        # independent of background desktop services (which cannot activate).
        app.write_text('from PyQt6.QtCore import QTimer\nfrom PyQt6.QtGui import QColor, QPainter\nfrom PyQt6.QtWidgets import QApplication, QWidget\napp=QApplication([])\nwindows=[]\ntick=0\nclass Window(QWidget):\n def paintEvent(self,event):\n  p=QPainter(self);p.fillRect(self.rect(),QColor("#202020"))\n  p.fillRect(20,20,8,8,QColor("red" if tick%2 else "blue"));p.end()\nfor i in range(5):\n w=Window();w.setWindowTitle("exclusive-test-"+str(i));w.resize(900,650);w.show();windows.append(w)\ndef damage():\n global tick\n tick+=1\n for w in windows:w.update(20,20,8,8)\ntimer=QTimer();timer.timeout.connect(damage);timer.start(80)\napp.exec()\n')
        start("windows", [sys.executable, str(app)])
        if os.environ.get("SUNSHINE_TEST_CHROMIUM") == "1":
            start("chromium", ["google-chrome", "--no-sandbox", "--disable-gpu", "--no-first-run", "--no-default-browser-check",
                               "--password-store=basic", "--ozone-platform=wayland", "--user-data-dir=" + str(directory / "chrome-profile"), "about:blank"])
            ready = directory / "browser-ready.js"
            ready.write_text("""
var timer=new QTimer();timer.interval=100;timer.timeout.connect(function(){
    if(workspace.stackingOrder.some(function(w){return String(w.resourceClass).indexOf('google-chrome')>=0;})) {
        timer.stop();print('SUNSHINE_TEST_BROWSER_READY');
    }
});timer.start();
""")
            browser_script = run("qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.loadScript", str(ready), "exclusive-test-browser-ready")
            run("qdbus6", "org.kde.KWin", "/Scripting/Script" + browser_script, "org.kde.kwin.Script.run")
            wait(lambda: "SUNSHINE_TEST_BROWSER_READY" in (directory / "kwin.log").read_text(), "private Chromium normal window")
            run("qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.unloadScript", "exclusive-test-browser-ready")
        time.sleep(.7)
        # Give each test window a distinct original connector and geometry.
        placement = directory / "place.js"
        placement.write_text("""
workspace.stackingOrder.filter(function(w) { return w.caption.indexOf('exclusive-test-')===0 || String(w.resourceClass)==='google-chrome'; }).forEach(function(w) {
    if(String(w.resourceClass)==='google-chrome') {
        w.fullScreen=false;w.setMaximize(false,false);
        workspace.sendClientToScreen(w,workspace.screens[0]);
        w.frameGeometry={x:100,y:200,width:1000,height:650};
        return;
    }
    var i=Number(w.caption.slice(-1));
    workspace.sendClientToScreen(w, workspace.screens[i%2]);
    w.frameGeometry={x:i%2 ? 1400 : 150, y:i%2 ? 120 : 220, width:i===2 || i===3 ? 600 : 900, height:i===2 || i===3 ? 400 : 650};
    if(i===4) w.minimized=true;
});
""")
        index = run("qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.loadScript", str(placement), "exclusive-test-placement")
        run("qdbus6", "org.kde.KWin", "/Scripting/Script" + index, "org.kde.kwin.Script.run")
        time.sleep(.2)
        run("qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.unloadScript", "exclusive-test-placement")
        normal_rectangles = stateful_rectangles("original-normal")
        assert len(normal_rectangles) == 2, normal_rectangles
        apply_states = "windows.forEach(function(w){if(w.caption.endsWith('2')) w.setMaximize(true,true);else w.fullScreen=true;});"
        stateful_bounds = stateful_rectangles("original-stateful", apply_states)
        # Stall only capture's timer, so timeout unloads it while windows are
        # unmaximized/out of fullscreen. Recovery must use the durable originals.
        helper_source = HELPER.read_text()
        stalled_source = helper_source.replace("        timer.start();\n    } catch(error)",
                                               "        timer.interval=10000;timer.start();\n    } catch(error)", 1)
        assert stalled_source != helper_source
        snapshot = Path(os.environ["XDG_STATE_HOME"]) / "porta/kwin-exclusive.json"
        HELPER.write_text(stalled_source)
        try:
            p = guardian()
            command(p, {"action": "prepare"}, ok=False)
            assert not snapshot.exists(), "timed-out snapshot was not rolled back"
            assert stateful_rectangles("snapshot-timeout-rollback") == stateful_bounds
            normal_after_timeout = stateful_rectangles("snapshot-timeout-normal", "windows.forEach(function(w){w.fullScreen=false;w.setMaximize(false,false);});")
            assert normal_after_timeout == normal_rectangles
            stateful_rectangles("snapshot-timeout-reapply", apply_states)
            p.stdin.close()
            assert p.wait(timeout=10) == 0
            print("PASS: timeout unload mid-snapshot rolls back maximized/fullscreen states and preserves normal rectangles", flush=True)
            # Kill the guardian after mutation, then exercise real ExecStopPost.
            p = guardian()
            p.stdin.write(json.dumps({"action": "prepare"}) + "\n")
            p.stdin.flush()
            wait(lambda: snapshot.exists() and json.loads(snapshot.read_text()).get("snapshot_pending"), "durable pre-mutation snapshot")
            wait(lambda: stateful_rectangles("snapshot-kill-normal-" + str(time.monotonic_ns())) == normal_rectangles, "temporary state exit before guardian kill")
            p.kill()
            p.wait(timeout=5)
            p.stdin.close()
            run(sys.executable, str(HELPER), "restore")
            assert not snapshot.exists()
            assert stateful_rectangles("snapshot-kill-rollback") == stateful_bounds
            assert module.restored(saved, state())
            print("PASS: guardian killed mid-snapshot recovers original window states from disk", flush=True)
        finally:
            HELPER.write_text(helper_source)
        first = start("landscape", [str(directory / "owner"), "Porta-test-1", "3120", "1440"])
        wait(lambda: any(o["name"] == "Virtual-Porta-test-1" for o in state()), "landscape owned output")
        target = next(o for o in state() if o["name"] == "Virtual-Porta-test-1")
        run("kscreen-doctor", f"output.{target['id']}.scale.2.5")
        p = guardian()
        command(p, {"action": "enter", "output": "Virtual-Porta-test-1"})
        assert mirrors("Virtual-Porta-test-1")
        wait(plasma_exclusive, "Plasma desktop and panels on sole virtual output")
        assert plasma()["heights"] == [70] * len(plasma_before["heights"]), plasma()
        snapshot = Path(os.environ["XDG_STATE_HOME"]) / "porta/kwin-exclusive.json"
        snapshot_before = snapshot.read_text()
        assert [panel["height"] for panel in json.loads(snapshot_before)["plasma"]["panels"]] == [44] * len(plasma_before["heights"])
        assert len(json.loads(snapshot_before)["windows"]) >= (6 if os.environ.get("SUNSHINE_TEST_CHROMIUM") == "1" else 5)
        assert len({w["output"] for w in json.loads(snapshot_before)["windows"]}) >= 2
        print("PASS: virtual primary, physical connectors remain enabled and mirror its UUID", flush=True)
        print("PASS: Plasma desktop and panels follow sole virtual output", flush=True)
        # Reuse the output as the C++ lease does: hotplug can restore KWin's layout.
        target = next(o for o in state() if o["name"] == "Virtual-Porta-test-1")
        run("kscreen-doctor", f"output.{target['id']}.addCustomMode.1440.3120.60000.reduced")
        target = next(o for o in state() if o["name"] == "Virtual-Porta-test-1")
        portrait_mode = next(m["id"] for m in target["modes"] if m["size"] == {"width": 1440, "height": 3120})
        run("kscreen-doctor", f"output.{target['id']}.mode.{portrait_mode}")
        assert mirrors("Virtual-Porta-test-1")
        command(p, {"action": "resize", "output": "Virtual-Porta-test-1"})
        resized = stateful_rectangles("resized-stateful")
        for bounds in resized.values():
            assert bounds["x"] >= 0 and bounds["y"] >= 0 and bounds["x"] + bounds["width"] <= 577 and bounds["y"] + bounds["height"] <= 1249, resized
        print("PASS: maximized/fullscreen windows refit the resized virtual viewport", flush=True)
        assert snapshot.read_text() == snapshot_before, "reconnect overwrote original snapshot"
        assert plasma()["heights"] == [70] * len(plasma_before["heights"]), plasma()
        assert mirrors("Virtual-Porta-test-1")
        target = next(o for o in state() if o["name"] == "Virtual-Porta-test-1")
        assert module.mode_of(target)["size"] == {"width": 1440, "height": 3120}
        print("PASS: landscape→portrait resize keeps physical mirrors enabled and original snapshot", flush=True)
        command(p, {"action": "restore"})
        assert module.restored(saved, state())
        assert not snapshot.exists()
        first.stdin.close()
        first.wait(timeout=5)
        wait(lambda: plasma() == plasma_before, "original Plasma desktop/panel placement")
        recovered_normal = stateful_rectangles("recovered-normal", "windows.forEach(function(w){w.fullScreen=false;w.setMaximize(false,false);});")
        assert recovered_normal == normal_rectangles, (normal_rectangles, recovered_normal)
        stateful_rectangles("reapply-stateful", apply_states)
        print("PASS: later unmaximize and fullscreen exit preserve original 600x400 normal rectangles", flush=True)
        print("PASS: exact modes/positions/scale/priority and original window geometry restored", flush=True)
        second = start("portrait", [str(directory / "owner"), "Porta-test-2", "1440", "3120"])
        wait(lambda: any(o["name"] == "Virtual-Porta-test-2" for o in state()), "portrait owned output")
        portrait = next(o for o in state() if o["name"] == "Virtual-Porta-test-2")
        run("kscreen-doctor", f"output.{portrait['id']}.scale.2.5")
        assert module.mode_of(portrait)["size"] == {"width": 1440, "height": 3120}
        print("PASS: portrait 1440×3120 protocol-owned output", flush=True)
        # A closed parent lifeline simulates Sunshine dying without teardown.
        command(p, {"action": "enter", "output": "Virtual-Porta-test-2"})
        p.stdin.close()
        assert p.wait(timeout=25) == 0, (directory / "guardian.log").read_text()
        assert module.restored(saved, state()) and not snapshot.exists()
        assert plasma()["heights"] == plasma_before["heights"], plasma()
        print("PASS: parent crash/EOF restores immediately", flush=True)
        # Guardian killed with the service: ExecStopPost restores persisted data.
        p = guardian()
        command(p, {"action": "enter", "output": "Virtual-Porta-test-2"})
        p.kill()
        p.wait(timeout=5)
        run(sys.executable, str(HELPER), "restore")
        assert module.restored(saved, state()) and not snapshot.exists()
        assert plasma()["heights"] == plasma_before["heights"], plasma()
        print("PASS: killed guardian recovered from disk by service/emergency restore", flush=True)
        # Real C++ lease: retains ownership, cancels on reconnect and expires after disconnect.
        p.stdin.close()
        p.wait(timeout=10)
        env = os.environ.copy()
        env["SUNSHINE_TEST_KWIN_EXCLUSIVE_OUTPUT"] = "Virtual-Porta-test-2"
        env["SUNSHINE_SKIP_CONFIG_MIGRATION"] = "1"
        result = subprocess.run([str(BUILD / "tests/test_sunshine"),
                                 "--gtest_filter=KwinExclusiveNestedTest.*"],
                                env=env, cwd=directory, capture_output=True, text=True, timeout=30)
        (directory / "native-lease.log").write_text(result.stdout + result.stderr)
        assert result.returncode == 0, result.stdout + result.stderr
        assert module.restored(saved, state()) and not snapshot.exists()
        assert plasma()["heights"] == plasma_before["heights"], plasma()
        assert result.stdout.count("[       OK ]") == 5, result.stdout
        print("PASS: C++ grace/resume/expiration, killed-guardian recovery, immediate exit restore (5 tests)", flush=True)
        # Live manual restore while the helper still owns the lock.
        p = guardian()
        command(p, {"action": "enter", "output": "Virtual-Porta-test-2"})
        run(sys.executable, str(HELPER), "restore")
        assert module.restored(saved, state()) and not snapshot.exists()
        assert plasma()["heights"] == plasma_before["heights"], plasma()
        print("PASS: manual emergency restore reaches active guardian", flush=True)
        p.wait(timeout=10)
        # Use the private PipeWire policy profile for actual C++ captures too.
        start("wireplumber-policy", ["wireplumber", "--profile", "policy"])
        wait(lambda: any(str(o.get("info", {}).get("props", {}).get("application.name", "")).startswith("WirePlumber")
                         for o in json.loads(run("pw-dump"))), "private PipeWire policy manager")
        # Force an acknowledged mismatch on every pass, including each new
        # guardian's startup. Both Python and the native capture use test copies.
        helper_source = HELPER.read_text()
        staged_helper = BUILD / "tests/test_assets/kwin-exclusive.py"
        staged_source = staged_helper.read_text()
        HELPER.write_text(helper_source.replace("pending.length && tries<40", "pending.length && tries<1"))
        staged_helper.write_text(staged_source.replace("pending.length && tries<40", "pending.length && tries<1"))
        try:
            pending_before = set(snapshot.parent.glob("kwin-exclusive.windows-pending-*.json"))
            p = guardian()
            command(p, {"action": "enter", "output": "Virtual-Porta-test-2"})
            originals = json.loads(snapshot.read_text())["windows"]
            command(p, {"action": "restore"})
            assert not snapshot.exists()
            pending = set(snapshot.parent.glob("kwin-exclusive.windows-pending-*.json")) - pending_before
            assert len(pending) == 1
            archive = pending.pop()
            retained = archive.read_bytes()
            assert json.loads(retained)["windows"] == originals
            assert json.loads(retained)["output_recovery"] == "exact"
            assert not json.loads(retained).get("window_abandoned")
            p.stdin.close()
            assert p.wait(timeout=10) == 0
            # Exercise the actual service launcher entry point, with only its
            # account/migration/session discovery and host child made private.
            launcher_dir = directory / "launcher"
            launcher_dir.mkdir()
            launcher = launcher_dir / "porta-host-launch"
            launcher.write_text((ROOT / "src_assets/linux/porta/porta-host-launch.in").read_text().replace(
                "@PORTA_LIBEXEC_DIR@", str(launcher_dir)))
            launcher.chmod(0o700)
            wrapper = "SOURCE=" + repr(str(ROOT / "src_assets/linux/porta/porta_host.py")) + "\n"
            wrapper += "GUARDIAN=" + repr(str(HELPER)) + "\n"
            wrapper += '''import importlib.util, os, signal, subprocess, sys
from pathlib import Path
spec=importlib.util.spec_from_file_location("nested_host", SOURCE)
host=importlib.util.module_from_spec(spec);spec.loader.exec_module(host)
assert "/sunshine-exclusive-" in os.environ["XDG_RUNTIME_DIR"]
assert Path(os.environ["PORTA_HOST_STATE_DIR"]).is_relative_to(Path(os.environ["EXCLUSIVE_TEST_ROOT"]))
config=Path(__file__).parent / "config";config.mkdir(exist_ok=True)
(config / "host.conf").write_text(host.FRESH_CONFIG)
host.GUARDIAN=GUARDIAN
host.base_environment=lambda _: dict(os.environ)
host.migrate=lambda _: (config, "fixture")
host.migrate_microphone_default=lambda _: None
host.optimus_arguments=lambda _: []
supervisor_type=host.Supervisor
children=[]
def supervisor(*args, **kwargs):
    value=supervisor_type(*args, detector=lambda *_: ("private-fixture", dict(os.environ)), **kwargs)
    def spawn(_args, **options):
        child=subprocess.Popen([sys.executable, "-c", "import signal;signal.pause()"], **options)
        children.append(child);value.stopping.set()
        print("LAUNCHER_FIXTURE_STARTED", flush=True)
        return child
    value.spawn=spawn
    return value
host.Supervisor=supervisor
try:
    sys.exit(host.main())
finally:
    for child in children:
        if child.poll() is None:
            os.killpg(child.pid, signal.SIGTERM);child.wait(timeout=5)
'''
            (launcher_dir / "porta_host.py").write_text(wrapper)
            launcher_env = dict(os.environ, PORTA_HOST_STATE_DIR=str(snapshot.parent))
            module.atomic_save(snapshot.parent / "session-environment.json", {
                key: launcher_env[key] for key in ("WAYLAND_DISPLAY", "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS", "PORTA_HOST_STATE_DIR")})
            for action in ("serve", "restore"):
                p = guardian()
                command(p, {"action": "enter", "output": "Virtual-Porta-test-2"})
                pending_originals = json.loads(snapshot.read_text())["windows"]
                p.kill()
                p.wait(timeout=5)
                p.stdin.close()
                before = set(snapshot.parent.glob("kwin-exclusive.windows-pending-*.json"))
                result = subprocess.run([str(launcher), action], env=launcher_env, capture_output=True, text=True, timeout=20)
                (directory / ("launcher-" + action + ".log")).write_text(result.stdout + result.stderr)
                assert result.returncode == 0, result.stdout + result.stderr
                assert ("LAUNCHER_FIXTURE_STARTED" in result.stdout) == (action == "serve")
                detached = set(snapshot.parent.glob("kwin-exclusive.windows-pending-*.json")) - before
                assert len(detached) == 1 and not snapshot.exists()
                assert json.loads(detached.pop().read_text())["windows"] == pending_originals
                durable = {path: path.read_bytes() for path in snapshot.parent.glob("kwin-exclusive.windows-pending-*.json")}
                result = subprocess.run([str(launcher), action], env=launcher_env, capture_output=True, text=True, timeout=20)
                assert result.returncode == 0 and not snapshot.exists(), result.stdout + result.stderr
                assert all(path.read_bytes() == data for path, data in durable.items())
            print("PASS: launcher ExecStart serve and ExecStopPost restore exit 0 on persistent window mismatch; repeated starts preserve pending originals without replay", flush=True)
            # A killed guardian leaves a second active transaction: startup must
            # detach its mismatches and actually serve the next prepare request.
            p = guardian()
            command(p, {"action": "enter", "output": "Virtual-Porta-test-2"})
            p.kill()
            p.wait(timeout=5)
            p.stdin.close()
            p = guardian()
            command(p, {"action": "prepare"})
            assert snapshot.exists() and "output_recovery" not in json.loads(snapshot.read_text())
            assert archive.read_bytes() == retained
            p.kill()
            p.wait(timeout=5)
            p.stdin.close()
            # Go through platf::display, with a counted synthetic physical
            # fallback, and require an owned 2880x1800 source and actual pixels.
            pending_env = env.copy()
            pending_env["SUNSHINE_TEST_KWIN_PENDING_RECOVERY"] = "1"
            result = subprocess.run([str(BUILD / "tests/test_sunshine"),
                                     "--gtest_filter=KwinCaptureReconnectNestedTest.PendingWindowsPermitNativeCaptureWithoutPhysicalFallback"],
                                    env=pending_env, cwd=directory, capture_output=True, text=True, timeout=35)
            (directory / "pending-reconnect.log").write_text(result.stdout + result.stderr)
            assert result.returncode == 0 and "[       OK ]" in result.stdout, f"exit={result.returncode}\n" + result.stdout + result.stderr
            assert not snapshot.exists() and module.restored(saved, state())
            assert archive.read_bytes() == retained
            assert len(set(snapshot.parent.glob("kwin-exclusive.windows-pending-*.json")) - pending_before) >= 3
            print("PASS: persistent pending originals survive old restore, EOF and new guardians; prepare served and owned 2880x1800 pixels captured with zero physical fallbacks", flush=True)
        finally:
            HELPER.write_text(helper_source)
            staged_helper.write_text(staged_source)
        p = guardian()
        command(p, {"action": "enter", "output": "Virtual-Porta-test-2"})
        p.send_signal(signal.SIGTERM)
        assert p.wait(timeout=10) == 0
        p.stdin.close()
        assert not snapshot.exists() and module.restored(saved, state())
        print("PASS: SIGTERM while the private desktop is alive restores exactly once", flush=True)
        # Simulate an older compositor/missing replication helper. Nothing powers
        # off: independent physical desktops are moved outside the stream viewport.
        (directory / "porta-kwin-output").rename(directory / "porta-kwin-output.unavailable")
        p = guardian()
        command(p, {"action": "enter", "output": "Virtual-Porta-test-2"})
        fallback = json.loads(snapshot.read_text())
        assert fallback["policy"] == "move"
        actual = state()
        assert all(o["enabled"] for o in actual)
        assert all(o.get("replicationSource", 0) == 0 for o in actual)
        assert all(o["pos"]["x"] >= 676 for o in actual if not module.owned(o))
        index = json.loads(run("qdbus6", "org.kde.plasmashell", "/PlasmaShell", "org.kde.PlasmaShell.evaluateScript",
                               "print(JSON.stringify(screenForConnector('Virtual-Porta-test-2')));"))
        assert plasma()["panels"] and all(s == index for s in plasma()["panels"])
        assert len(plasma()["desktops"]) == 3
        def windows_in_virtual_viewport():
            for row in fallback["windows"]:
                info = run("qdbus6", "org.kde.KWin", "/KWin", "org.kde.KWin.getWindowInfo", row["id"])
                values = dict(line.split(": ", 1) for line in info.splitlines() if ": " in line)
                if values.get("minimized") == "true":
                    continue  # Hidden windows need not render a phone-sized buffer.
                if "x" in values:
                    if float(values["x"]) < 0 or float(values["y"]) < 0 or float(values["x"]) + float(values["width"]) > 578 or float(values["y"]) + float(values["height"]) > 1250:
                        return False
            return True
        wait(windows_in_virtual_viewport, "all saved windows inside virtual viewport")
        print("PASS: unavailable-replication fallback keeps physical desktops on, panels/windows on virtual; physical wallpaper desktops remain", flush=True)
        command(p, {"action": "restore"})
        assert module.restored(saved, state()) and not snapshot.exists()
        assert plasma()["heights"] == plasma_before["heights"], plasma()
        p.stdin.close()
        assert p.wait(timeout=10) == 0
        (directory / "porta-kwin-output.unavailable").rename(directory / "porta-kwin-output")

        # Missing Plasma containments must keep recovery state after restoring
        # outputs. A later guardian must preserve a newly chosen monitor layout.
        p = guardian()
        command(p, {"action": "enter", "output": "Virtual-Porta-test-2"})
        p.kill()
        p.wait(timeout=5)
        pending = json.loads(snapshot.read_text())
        pending["plasma"]["panels"].append({"id": 99999999, "output": saved[0]["name"]})
        module.atomic_save(snapshot, pending)
        def restore_cli():
            return subprocess.run([sys.executable, str(HELPER), "restore"], capture_output=True, text=True, timeout=25)
        result = restore_cli()
        assert result.returncode != 0 and "Plasma restore incomplete" in result.stderr, result.stderr
        assert json.loads(snapshot.read_text())["output_recovery"] == "exact"
        assert json.loads(snapshot.read_text())["panel_recovery"] == "exact"
        assert plasma()["heights"] == plasma_before["heights"]
        run("qdbus6", "org.kde.plasmashell", "/PlasmaShell", "org.kde.PlasmaShell.evaluateScript",
            "panels().forEach(function(p){p.height=52;});")
        assert module.restored(saved, state())
        current = {o["name"]: o for o in state()}
        run("kscreen-doctor", f"output.{current[saved[0]['name']]['id']}.position.50,75",
            f"output.{current[saved[1]['name']]['id']}.position.1600,25")
        newer = module.snapshot_outputs(state())
        result = restore_cli()
        assert result.returncode != 0 and snapshot.exists()
        assert module.restored(newer, state()), "Completed recovery overwrote a newer layout"
        assert plasma()["heights"] == [52] * len(plasma_before["heights"]), "Completed panel recovery overwrote a later thickness choice"
        print("PASS: missing Plasma assignment retains state; repeated recovery preserves a newer output layout", flush=True)
        pending = json.loads(snapshot.read_text())
        pending["identity"]["boot"] = "previous-test-boot"
        module.atomic_save(snapshot, pending)
        assert restore_cli().returncode == 0
        assert not snapshot.exists() and list(snapshot.parent.glob("kwin-exclusive.stale-*.json"))
        assert module.restored(newer, state())
        print("PASS: foreign-boot snapshot archived without changing the current layout", flush=True)
        module.doctor(module.restore_args(saved, state()))  # Reset only the private test fixture.
        run("qdbus6", "org.kde.plasmashell", "/PlasmaShell", "org.kde.PlasmaShell.evaluateScript",
            "panels().forEach(function(p){p.height=44;});")
        print("PASS: touch panel 44→70 at 250%, disconnect/crash/emergency size restore and durable completed-stage retry", flush=True)

        # Remove a task-owned original connector while mirrored. Degraded
        # recovery must bring the desktop back to the remaining physical outputs.
        unplug = start("unplugged", [str(directory / "owner"), "Desk-recovery-unplug", "1280", "900"])
        unplugged_name = "Virtual-Desk-recovery-unplug"
        extra = wait(lambda: next((o for o in state() if o["name"] == unplugged_name), None), "removable original connector")
        run("kscreen-doctor", f"output.{extra['id']}.priority.1")
        p = guardian()
        command(p, {"action": "enter", "output": "Virtual-Porta-test-2"})
        unplug.stdin.close()
        unplug.wait(timeout=5)
        wait(lambda: all(o["name"] != unplugged_name for o in state()), "original connector unplugged")
        log_offset = (directory / "guardian.log").stat().st_size
        command(p, {"action": "restore"}, ok=False)
        assert json.loads(snapshot.read_text())["output_recovery"] == "degraded"
        assert "Degraded desktop recovery completed" in (directory / "guardian.log").read_text()[log_offset:]
        physical = [o for o in state() if not module.owned(o)]
        assert physical and all(o["enabled"] and not o.get("replicationSource", 0) for o in physical)
        indices = json.loads(run("qdbus6", "org.kde.plasmashell", "/PlasmaShell", "org.kde.PlasmaShell.evaluateScript",
                                 "print(JSON.stringify(" + json.dumps([o["name"] for o in physical]) + ".map(function(n){return screenForConnector(n);})));"))
        assert plasma()["panels"] and all(s in indices for s in plasma()["panels"])
        print("PASS: unplugged original triggers preferred physical modes and verified panel/window recovery; original snapshot retained", flush=True)
        p.stdin.close()
        assert p.wait(timeout=15) != 0  # Deliberately retained degraded state.
        second.stdin.close()
        second.wait(timeout=5)
        # Retain the degraded fixture for inspection but remove it from the live
        # recovery path before starting a fresh, real capture lifecycle.
        snapshot.rename(snapshot.with_suffix(".degraded-fixture.json"))
        env["SUNSHINE_TEST_KWIN_CAPTURE_RECONNECT"] = "1"
        result = subprocess.run([str(BUILD / "tests/test_sunshine"),
                                 "--gtest_filter=KwinCaptureReconnectNestedTest.*",
                                 "--gtest_repeat=" + os.environ.get("SUNSHINE_TEST_RESIZE_REPEAT", "1")],
                                env=env, cwd=directory, capture_output=True, text=True, timeout=90)
        (directory / "capture-resize.log").write_text(result.stdout + result.stderr)
        assert result.returncode == 0 and "[       OK ]" in result.stdout, result.stdout + result.stderr
        evidence = directory / "in-session-resize.log"
        assert evidence.exists(), "in-session resize proof was not produced"
        print(evidence.read_text(), end="", flush=True)
        assert not any(module.owned(o) for o in state())
        print("PASS: real kwin_display landscape capture, retained screencast portrait reconnect, portrait PipeWire frames and final removal", flush=True)
        # A compositor/session teardown must stop all recovery work promptly,
        # retain originals, then archive their foreign identity on the next login.
        p = guardian()
        command(p, {"action": "prepare"})
        command(p, {"action": "effects", "sessions": 1, "enabled": True})
        assert snapshot.exists() and effects_path.exists()
        started = time.monotonic()
        compositor.terminate()
        compositor.wait(timeout=10)
        assert p.wait(timeout=3) != 0
        p.stdin.close()
        assert time.monotonic() - started < 3
        assert snapshot.exists() and effects_path.exists()
        print("PASS: compositor loss stops guardian promptly and retains display/effect snapshots", flush=True)
        compositor = start("kwin-restarted", ["kwin_wayland", "--virtual", "--width", "1280", "--height", "900", "--output-count", "2", "--socket", "exclusive-test", "--no-lockscreen", "--no-kactivities"])
        wait(lambda: (Path(os.environ["XDG_RUNTIME_DIR"]) / "exclusive-test").is_socket() and bus.name_has_owner("org.kde.KWin"), "replacement private compositor")
        next_layout = module.snapshot_outputs(state())
        run(sys.executable, str(HELPER), "restore")
        assert not snapshot.exists() and not effects_path.exists()
        assert module.restored(next_layout, state())
        assert list(snapshot.parent.glob("kwin-exclusive.stale-*.json"))
        assert list(effects_path.parent.glob("kwin-effects.stale-*.json"))
        print("PASS: next login archives foreign snapshots without replaying old window IDs or layout", flush=True)
    except Exception:
        for path in directory.glob("*.log"):
            print(f"--- {path.name} ---\n{path.read_text()[-10000:]}", file=sys.stderr)
        raise
    finally:
        for process in reversed(children):
            if process.pid in groups:
                try:
                    os.killpg(process.pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass
            if process.poll() is None:
                if process.pid not in groups:
                    process.terminate()
                try:
                    process.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    if process.pid in groups:
                        os.killpg(process.pid, signal.SIGKILL)
                    else:
                        process.kill()
                    process.wait(timeout=5)
            print(f"NESTED_STOPPED pid={process.pid} status={process.poll()}", flush=True)
        for log in logs:
            log.close()
    return 0


if __name__ == "__main__":
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    sys.exit(inner() if "--inner" in sys.argv else outer())
