#!/usr/bin/python3
"""Benchmark real KWin/PipeWire/NVENC/RTP inside private desktop and loopback sockets.

Usage: heavy python3 tests/integration/linux/kwin_latency_nested.py ARTIFACT_DIR 60
Trace starts at PipeWire dequeue, not at input or physical compositor presentation.
Set SUNSHINE_TEST_ONEPASS=1 to compare single-pass NVENC.
Set SUNSHINE_TEST_DURATION=45 for at least 100 sparse updates.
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
import time

ROOT = Path(__file__).resolve().parents[3]
BUILD = Path(os.environ.get("SUNSHINE_TEST_BUILD_DIR", ROOT / "cmake-build-kwin"))


def outer(destination, fps):
    """Create private session sockets and terminate only this harness's process group."""
    destination.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="sunshine-exclusive-", dir=destination) as directory, tempfile.TemporaryDirectory(prefix="sunshine-exclusive-") as short:
        # Unix socket paths must fit sockaddr_un; keep all state at the destination.
        alias = Path(short) / "state"
        alias.symlink_to(directory, target_is_directory=True)
        env = os.environ.copy()
        for key in ("DISPLAY", "SESSION_MANAGER", "DBUS_SESSION_BUS_ADDRESS", "DBUS_STARTER_ADDRESS", "DBUS_STARTER_BUS_TYPE", "PIPEWIRE_REMOTE"):
            env.pop(key, None)
        for name in ("RUNTIME", "CONFIG", "DATA", "STATE", "CACHE"):
            path = alias / name.lower()
            path.mkdir(mode=0o700)
            env[f"XDG_{name}_DIR" if name == "RUNTIME" else f"XDG_{name}_HOME"] = str(path)
        env.update(WAYLAND_DISPLAY="latency-test", QT_QPA_PLATFORM="wayland", QT_QUICK_BACKEND="software",
                   KWIN_WAYLAND_NO_PERMISSION_CHECKS="1", KWIN_COMPOSE="O2", QT_NO_XDG_DESKTOP_PORTAL="1",
                   KDE_DEBUG="1", XDG_CURRENT_DESKTOP="KDE", SUNSHINE_HOST_LATENCY_TRACE="1",
                   SUNSHINE_TEST_KWIN_LATENCY="1", SUNSHINE_TEST_FPS=str(fps), GCOV_PREFIX=str(Path(directory) / "gcov"))
        process = subprocess.Popen(["dbus-run-session", "--", sys.executable, str(Path(__file__).resolve()), "--inner", str(destination), str(fps)],
                                   cwd=directory, env=env, start_new_session=True)
        print(f"LATENCY_SESSION pid={process.pid} cwd={directory}", flush=True)
        try:
            return process.wait(timeout=120)
        finally:
            try:
                os.killpg(process.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass


def inner(destination, fps):
    """Start headless KWin and an animated Wayland window before the video-only gtest."""
    assert "/sunshine-exclusive-" in os.environ["XDG_RUNTIME_DIR"]
    children = []
    logs = []

    def start(name, args):
        log = (destination / (name + ".log")).open("w")
        logs.append(log)
        p = subprocess.Popen(args, stdout=log, stderr=log)
        children.append(p)
        print(f"LATENCY_PROCESS name={name} pid={p.pid}", flush=True)
        return p

    try:
        start("pipewire", ["pipewire"])
        # Link private screencast nodes without audio/Bluetooth/device discovery.
        start("wireplumber-policy", ["wireplumber", "--profile", "policy"])
        start("kwin", ["kwin_wayland", "--virtual", "--width", "1280", "--height", "720", "--output-count", "1", "--socket", "latency-test", "--no-lockscreen", "--no-kactivities"])
        import dbus
        bus = dbus.SessionBus()
        end = time.monotonic() + 15
        while not ((Path(os.environ["XDG_RUNTIME_DIR"]) / "latency-test").is_socket() and bus.name_has_owner("org.kde.KWin")):
            assert time.monotonic() < end, "private KWin startup timed out"
            time.sleep(.05)
        app = Path(os.environ["XDG_RUNTIME_DIR"]).parent / "motion.py"
        app.write_text('''from PyQt6.QtWidgets import QApplication, QWidget
from PyQt6.QtCore import QTimer, Qt
from PyQt6.QtGui import QPainter, QColor
import time, random
app=QApplication([])
class Motion(QWidget):
 def __init__(self):
  super().__init__(); self.n=0; self.started=None; self.phase=None; self.next=0; self.rng=random.Random(42)
  self.setWindowTitle("Porta isolated latency motion")
  self.timer=QTimer(self); self.timer.setTimerType(Qt.TimerType.PreciseTimer); self.timer.timeout.connect(self.tick); self.timer.start(4)
 def tick(self):
  screen=next((s for s in app.screens() if s.name().startswith("Virtual-Sunshine-")),None)
  if screen is None: return
  if self.started is None:
   self.started=time.monotonic(); self.setGeometry(screen.geometry()); self.show(); self.windowHandle().setScreen(screen); self.showFullScreen()
  age=time.monotonic()-self.started
  phase="continuous" if age<10 else "idle" if age<12 else "sparse"
  if phase!=self.phase:
   self.phase=phase; print("MOTION phase="+phase+" now_ns="+str(time.monotonic_ns()), flush=True)
  if phase=="continuous" or (phase=="sparse" and age>=self.next):
   self.n+=1; self.update(); self.next=age+(self.rng.uniform(.15,.4) if phase=="sparse" else 0)
 def paintEvent(self,event):
  p=QPainter(self); p.fillRect(self.rect(),QColor(20,30,40)); p.fillRect((self.n*37)%max(1,self.width()-200),0,200,self.height(),QColor(180,220,90)); p.setPen(QColor("white")); p.drawText(50,100,str(self.n)); p.end()
w=Motion(); app.exec()
''')
        start("motion", [sys.executable, str(app)])
        capture = start("capture", [str(BUILD / "tests/test_sunshine"), "--gtest_filter=KwinLatencyNestedTest.CaptureEncodeAndSend"])
        status = capture.wait(timeout=90)
        shutil.copy2(Path.cwd() / "test_sunshine.log", destination / "trace.log")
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
    summarize(destination, fps)
    return 0


def summarize(destination, fps):
    """Join monotonic per-frame milestones and save measured percentile tables."""
    trace = (destination / "trace.log").read_text()
    assert "Found HEVC encoder: hevc_nvenc [nvenc]" in trace, "NVENC was not selected; refusing to label a fallback measurement"
    frames = {}
    for stage, origin, now, frame in re.findall(r"HOST_LATENCY stage=(\w+) origin_ns=(\d+) now_ns=(\d+) frame=(\d+)", trace):
        frames.setdefault(int(origin), {})[stage] = int(now)
    with (destination / "frame-times.csv").open("w", newline="") as file:
        writer = csv.writer(file)
        columns = ["captured", "convert", "encode", "encoded", "packetize", "sent"]
        writer.writerow(["dequeue_ns", *columns])
        for origin, row in sorted(frames.items()):
            if all(column in row for column in columns):
                times = [origin, *(row[column] for column in columns)]
                assert times == sorted(times), "Non-monotonic per-frame pipeline milestones"
            writer.writerow([origin, *(row.get(column, "") for column in columns)])
    motion = [(phase, int(now)) for phase, now in re.findall(r"MOTION phase=(\w+) now_ns=(\d+)", (destination / "motion.log").read_text())]
    output = {"fps": fps, "method": "private headless KWin O2, 2880x1800 HEVC NVENC p1, loopback production RTP/FEC sender, monotonic dequeue to last send call", "phases": {}}
    stages = (("dequeue_to_capture", None, "captured"), ("dequeue_to_convert", None, "convert"), ("convert_to_encode", "convert", "encode"), ("encode", "encode", "encoded"), ("queue", "encoded", "packetize"), ("packetize_send", "packetize", "sent"), ("dequeue_to_sent", None, "sent"))
    for phase, start in motion:
        stop = next((t for _, t in motion if t > start), 2**63)
        # Exclude stream startup, probing, and the first two seconds of continuous motion.
        lower = start + 2_000_000_000 if phase == "continuous" else start
        rows = {o: row for o, row in frames.items() if lower <= o < stop and "sent" in row}
        table = {}
        for label, first, last in stages:
            values = sorted((row[last] - (row[first] if first else origin)) / 1e6 for origin, row in rows.items() if last in row and (not first or first in row))
            if values:
                table[label] = {"n": len(values), **{p: round(values[min(len(values)-1, int((len(values)-1)*q))], 4) for p, q in (("p50", .5), ("p95", .95), ("p99", .99))}}
        if rows:
            if phase == "sparse":
                origin = min(rows)
                output["first_frame_after_idle_ms"] = {"dequeue_to_sent":round((rows[origin]["sent"]-origin)/1e6,4), "update_request_to_sent_proxy":round((rows[origin]["sent"]-start)/1e6,4)}
            origins = sorted(rows)
            table["observed_fps"] = round((len(origins)-1)*1e9/(origins[-1]-origins[0]), 3) if len(origins)>1 else None
            values = [(row["sent"]-origin)/1e6 for origin,row in rows.items()]
            edges = [0, 1, 2, 4, 8, 16, 32, 64, float("inf")]
            if phase == "continuous":
                assert .9*fps <= table["observed_fps"] <= 1.03*fps, f"Capture failed the client FPS cap: {table['observed_fps']} vs {fps}"
            table["dequeue_to_sent_histogram_ms"] = {f"{a}-{b}":sum(a<=v<b for v in values) for a,b in zip(edges,edges[1:])}
        output["phases"][phase] = table
    assert any(p.get("dequeue_to_sent", {}).get("n", 0) > 50 for p in output["phases"].values()), "No usable captured-frame evidence; idle repeats are not measurements"
    (destination / "summary.json").write_text(json.dumps(output, indent=2)+"\n")
    print(json.dumps(output, indent=2), flush=True)


if __name__ == "__main__":
    if sys.argv[1] == "--inner":
        sys.exit(inner(Path(sys.argv[2]), int(sys.argv[3])))
    sys.exit(outer(Path(sys.argv[1]).resolve(), int(sys.argv[2])))
