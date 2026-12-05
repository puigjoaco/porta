#!/usr/bin/python3
"""Measure static-screen video bytes and change latency through real KWin/PipeWire/NVENC/RTP.

Usage: heavy python3 tests/integration/linux/kwin_static_idle_nested.py ARTIFACT_DIR 0|1
The second argument sets the client's static-idle opt-in (0 = today's repeat frames).
A private headless KWin shows a desktop-like window: 8 s of continuous scrolling,
then single small edits every 2-3 s with an unchanged screen in between. The
production sender writes to a loopback socket; every datagram is timestamped on
CLOCK_MONOTONIC, the same clock as the window's change log and the host trace.
No service, user config, input backend, or public network listener is used.
"""
import csv
import json
import os
from pathlib import Path
import re
import signal
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
BUILD = Path(os.environ.get("SUNSHINE_TEST_BUILD_DIR", ROOT / "cmake-build-kwin"))
DURATION = 44


def outer(destination, idle):
    """Create private session sockets and terminate only this harness's process group."""
    destination.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="sunshine-exclusive-", dir=destination) as directory, tempfile.TemporaryDirectory(prefix="sunshine-exclusive-") as short:
        alias = Path(short) / "state"
        alias.symlink_to(directory, target_is_directory=True)
        env = os.environ.copy()
        for key in ("DISPLAY", "SESSION_MANAGER", "DBUS_SESSION_BUS_ADDRESS", "DBUS_STARTER_ADDRESS", "DBUS_STARTER_BUS_TYPE", "PIPEWIRE_REMOTE"):
            env.pop(key, None)
        for name in ("RUNTIME", "CONFIG", "DATA", "STATE", "CACHE"):
            path = alias / name.lower()
            path.mkdir(mode=0o700)
            env[f"XDG_{name}_DIR" if name == "RUNTIME" else f"XDG_{name}_HOME"] = str(path)
        env.update(WAYLAND_DISPLAY="static-idle-test", QT_QPA_PLATFORM="wayland", QT_QUICK_BACKEND="software",
                   KWIN_WAYLAND_NO_PERMISSION_CHECKS="1", KWIN_COMPOSE="O2", QT_NO_XDG_DESKTOP_PORTAL="1",
                   KDE_DEBUG="1", XDG_CURRENT_DESKTOP="KDE", SUNSHINE_HOST_LATENCY_TRACE="1",
                   SUNSHINE_TEST_KWIN_STATIC_IDLE="1", SUNSHINE_TEST_STATIC_IDLE=str(idle),
                   SUNSHINE_TEST_DURATION=str(DURATION), GCOV_PREFIX=str(Path(directory) / "gcov"))
        process = subprocess.Popen(["dbus-run-session", "--", sys.executable, str(Path(__file__).resolve()), "--inner", str(destination), str(idle)],
                                   cwd=directory, env=env, start_new_session=True)
        print(f"STATIC_IDLE_SESSION pid={process.pid} cwd={directory}", flush=True)
        try:
            return process.wait(timeout=180)
        finally:
            try:
                os.killpg(process.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass


SCENE = '''from PyQt6.QtWidgets import QApplication, QWidget
from PyQt6.QtCore import QTimer, Qt
from PyQt6.QtGui import QPainter, QColor, QFont
import time, random
app=QApplication([])
class Desk(QWidget):
 def __init__(self):
  super().__init__(); self.scroll=0; self.typed=""; self.started=None; self.phase=None; self.next=0; self.rng=random.Random(7)
  self.setWindowTitle("Porta static idle scene")
  self.timer=QTimer(self); self.timer.setTimerType(Qt.TimerType.PreciseTimer); self.timer.timeout.connect(self.tick); self.timer.start(4)
 def tick(self):
  screen=next((s for s in app.screens() if s.name().startswith("Virtual-Porta-")),None)
  if screen is None: return
  if self.started is None:
   self.started=time.monotonic(); self.setGeometry(screen.geometry()); self.show(); self.windowHandle().setScreen(screen); self.showFullScreen()
  age=time.monotonic()-self.started
  phase="continuous" if age<8 else "sparse"
  if phase!=self.phase:
   self.phase=phase; self.next=age+2; print("SCENE phase="+phase+" now_ns="+str(time.monotonic_ns()), flush=True)
  if phase=="continuous":
   self.scroll+=1; self.update()
  elif age>=self.next:
   self.typed+="abcdefghijklmnopqrstuvwxyz"[len(self.typed)%26]; self.next=age+self.rng.uniform(2,3)
   print("CHANGE now_ns="+str(time.monotonic_ns()), flush=True); self.update()
 def paintEvent(self,event):
  p=QPainter(self); w=self.width(); h=self.height()
  for y in range(0,h,8): p.fillRect(0,y,w,8,QColor(30+y*40//h,50+y*30//h,90-y*30//h))
  p.fillRect(w//20,h//20,w*13//20,h*16//20,QColor(250,250,250)); p.setFont(QFont("DejaVu Sans Mono",14)); p.setPen(QColor(30,30,30))
  for i in range(48):
   n=i+self.scroll; p.drawText(w//20+12,h//20+40+i*28,f"{n:4d}  "+" ".join(f"word{(n*7+k)%97}" for k in range(12)))
  p.setPen(QColor(0,0,160)); p.drawText(w//20+12,h*17//20-20,"> "+self.typed)
  p.fillRect(w*27//40,h//20+80,w*12//40,h*15//20,QColor(255,255,255))
  for i in range(30): p.fillRect(w*27//40+20,h//20+120+i*40,(i*53)%500+100,20,QColor(180,190,210))
  p.end()
w=Desk(); app.exec()
'''


def inner(destination, idle):
    """Start headless KWin and the scene before the video-only gtest."""
    assert "/sunshine-exclusive-" in os.environ["XDG_RUNTIME_DIR"]
    children = []
    logs = []

    def start(name, args):
        log = (destination / (name + ".log")).open("w")
        logs.append(log)
        p = subprocess.Popen(args, stdout=log, stderr=log)
        children.append(p)
        print(f"STATIC_IDLE_PROCESS name={name} pid={p.pid}", flush=True)
        return p

    try:
        start("pipewire", ["pipewire"])
        start("wireplumber-policy", ["wireplumber", "--profile", "policy"])
        start("kwin", ["kwin_wayland", "--virtual", "--width", "1280", "--height", "720", "--output-count", "1", "--socket", "static-idle-test", "--no-lockscreen", "--no-kactivities"])
        import dbus
        import time
        bus = dbus.SessionBus()
        end = time.monotonic() + 15
        while not ((Path(os.environ["XDG_RUNTIME_DIR"]) / "static-idle-test").is_socket() and bus.name_has_owner("org.kde.KWin")):
            assert time.monotonic() < end, "private KWin startup timed out"
            time.sleep(.05)
        app = Path(os.environ["XDG_RUNTIME_DIR"]).parent / "scene.py"
        app.write_text(SCENE)
        start("scene", [sys.executable, str(app)])
        capture = start("capture", [str(BUILD / "tests/test_sunshine"), "--gtest_filter=KwinStaticIdleNestedTest.RecordsWireBytesAndChangeLatency"])
        status = capture.wait(timeout=DURATION + 60)
        shutil.copy2(Path.cwd() / "test_sunshine.log", destination / "trace.log")
        shutil.copy2(Path.cwd() / "datagrams.csv", destination / "datagrams.csv")
        assert status == 0, f"capture test failed: see {destination / 'capture.log'}"
    finally:
        for p in reversed(children):
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait()
        for log in logs:
            log.close()
    summarize(destination, idle)
    return 0


def percentile(values, q):
    values = sorted(values)
    return round(values[min(len(values) - 1, int((len(values) - 1) * q))], 3) if values else None


def summarize(destination, idle):
    """Static/active bytes per second and change-to-first-datagram latency."""
    trace = (destination / "trace.log").read_text()
    assert "Found AV1 encoder: av1_nvenc [nvenc]" in trace, "NVENC AV1 was not available; refusing a fallback measurement"
    assert "Creating encoder [av1_nvenc]" in trace, "the stream did not use av1_nvenc"
    # Captured frames: PipeWire dequeue time -> frame number.
    captured = sorted((int(origin), int(frame)) for origin, frame in re.findall(r"HOST_LATENCY stage=sent origin_ns=(\d+) now_ns=\d+ frame=(\d+)", trace))
    rows = [(int(r["arrival_ns"]), int(r["bytes"]), int(r["seq"]), int(r["frame"])) for r in csv.DictReader((destination / "datagrams.csv").open())]
    scene = (destination / "scene.log").read_text()
    phases = dict((p, int(t)) for p, t in re.findall(r"SCENE phase=(\w+) now_ns=(\d+)", scene))
    changes = [int(t) for t in re.findall(r"CHANGE now_ns=(\d+)", scene)]
    end = rows[-1][0]

    def rate(lo, hi):
        sel = [r for r in rows if lo <= r[0] < hi]
        seconds = (hi - lo) / 1e9
        return {"seconds": round(seconds, 3), "payload_Bps": round(sum(r[1] for r in sel) / seconds), "wire_Bps": round(sum(r[1] + 28 for r in sel) / seconds),
                "datagrams_per_s": round(len(sel) / seconds, 1), "frames_per_s": round(len({r[3] for r in sel}) / seconds, 1)}

    first_arrival = {}
    for arrival, _, _, frame in rows:
        first_arrival.setdefault(frame, arrival)
    latencies, dequeue_to_arrival = [], []
    static_windows = []
    for i, t in enumerate(changes):
        frame = next((f for origin, f in captured if origin >= t), None)
        if frame is not None and frame in first_arrival:
            latencies.append((first_arrival[frame] - t) / 1e6)
            origin = next(o for o, f in captured if f == frame)
            dequeue_to_arrival.append((first_arrival[frame] - origin) / 1e6)
        hi = changes[i + 1] if i + 1 < len(changes) else end
        if hi - t > 1_500_000_000:
            static_windows.append((t + 1_000_000_000, hi))
    # 16-bit RTP sequence numbers wrap; a verbatim resend repeats (sequence, frame).
    keys = [(r[2], r[3]) for r in rows]
    static_seconds = sum(hi - lo for lo, hi in static_windows) / 1e9
    static_rows = [r for lo, hi in static_windows for r in rows if lo <= r[0] < hi]
    static = {"windows": len(static_windows), "seconds": round(static_seconds, 3),
              "payload_Bps": round(sum(r[1] for r in static_rows) / static_seconds) if static_seconds else None,
              "wire_Bps": round(sum(r[1] + 28 for r in static_rows) / static_seconds) if static_seconds else None,
              "frames_per_s": round(len({r[3] for r in static_rows}) / static_seconds, 2) if static_seconds else None}
    output = {
        "static_idle": idle,
        "method": "private headless KWin, 2880x1800@120 AV1 NVENC p1 80 Mbps CBR, production RTP/FEC sender to loopback; wire = UDP payload + 28 B IPv4/UDP",
        "active": rate(phases["continuous"] + 2_000_000_000, phases["sparse"]),
        "static_after_1s": static,
        "sparse_phase_total": rate(phases["sparse"], end),
        "change_to_first_datagram_ms": {"n": len(latencies), "p50": percentile(latencies, .5), "p95": percentile(latencies, .95), "max": percentile(latencies, 1)},
        "dequeue_to_first_datagram_ms": {"n": len(dequeue_to_arrival), "p50": percentile(dequeue_to_arrival, .5), "p95": percentile(dequeue_to_arrival, .95), "max": percentile(dequeue_to_arrival, 1)},
        "duplicate_datagrams": len(keys) - len(set(keys)),
        "changes": len(changes),
    }
    (destination / "summary.json").write_text(json.dumps(output, indent=2) + "\n")
    print(json.dumps(output, indent=2), flush=True)


if __name__ == "__main__":
    if sys.argv[1] == "--inner":
        sys.exit(inner(Path(sys.argv[2]), int(sys.argv[3])))
    if sys.argv[1] == "--summarize":
        summarize(Path(sys.argv[2]), int(sys.argv[3]))
        sys.exit(0)
    sys.exit(outer(Path(sys.argv[1]).resolve(), int(sys.argv[2])))
