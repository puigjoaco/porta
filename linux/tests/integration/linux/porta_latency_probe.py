#!/usr/bin/python3
"""One-command private KWin→Sunshine→network→Moonlight EGL latency experiment.

Run --help. All process/state ownership belongs to a single run token. Pairing
PINs travel only through pipes; pairing output is discarded. No service control.
"""
import argparse
import csv
import errno
import json
import os
from pathlib import Path
import random
import re
import resource
import select
import shlex
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

HERE = Path(__file__).resolve().parent
SCRATCH = Path.home() / ".cache/porta/latency-probe"


def command(args, **kwargs):
    """Run a bounded nonsecret command and return captured stdout."""
    return subprocess.check_output(args, text=True, timeout=60, **kwargs).strip()


def private_env(directory):
    """Isolate display, DBus, PipeWire, application and desktop configuration."""
    env = os.environ.copy()
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "SESSION_MANAGER", "DBUS_SESSION_BUS_ADDRESS",
                "DBUS_STARTER_ADDRESS", "DBUS_STARTER_BUS_TYPE", "PIPEWIRE_REMOTE", "PULSE_SERVER",
                "PIPEWIRE_RUNTIME_DIR", "PULSE_RUNTIME_PATH"):
        env.pop(key, None)
    for name in ("RUNTIME", "CONFIG", "DATA", "STATE", "CACHE"):
        path = directory / name.lower()
        path.mkdir(mode=0o700)
        env[f"XDG_{name}_DIR" if name == "RUNTIME" else f"XDG_{name}_HOME"] = str(path)
    env.update(WAYLAND_DISPLAY="porta-probe", QT_QPA_PLATFORM="wayland", SDL_VIDEODRIVER="wayland",
               QT_QUICK_BACKEND="software", KWIN_WAYLAND_NO_PERMISSION_CHECKS="1", KWIN_COMPOSE="O2",
               QT_NO_XDG_DESKTOP_PORTAL="1", XDG_CURRENT_DESKTOP="KDE", KDE_DEBUG="1",
               SUNSHINE_LATENCY_PROBE_INPUT="1", SUNSHINE_HOST_LATENCY_TRACE="1",
               # Never open physical gamepads or HID devices from private clients.
               SDL_JOYSTICK_HIDAPI="0", SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT="0x0000/0x0000")
    # Keep optional portal services on the private bus from polluting progress.
    env["NO_AT_BRIDGE"] = "1"
    # No file chooser, camera or microphone portal is needed by this test.
    # Prevent private document portals from leaving FUSE mounts under /tmp.
    services = directory / "data/dbus-1/services"
    services.mkdir(parents=True)
    for name in ("org.freedesktop.portal.Desktop", "org.freedesktop.portal.Documents", "org.freedesktop.impl.portal.PermissionStore"):
        (services / (name+".service")).write_text(f"[D-BUS Service]\nName={name}\nExec=/bin/false\n")
    return env


class Processes:
    """Own and synchronously reap only the processes started for this node."""
    def __init__(self, destination):
        self.destination = destination
        self.children = []
        self.logs = []
        (destination / "ambient-start.json").write_text(json.dumps({"time_unix": time.time(), "loadavg": Path("/proc/loadavg").read_text().strip(), "cpu_count": os.cpu_count()}, indent=2)+"\n")

    def start(self, name, args, **kwargs):
        log = (self.destination / (name + ".log")).open("w")
        self.logs.append(log)
        child = subprocess.Popen(args, stdout=log, stderr=log, **kwargs)
        self.children.append(child)
        print(f"PROCESS machine={socket.gethostname()} name={name} pid={child.pid} cwd={Path.cwd()}", flush=True)
        return child

    def close(self):
        for child in reversed(self.children):
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()
        for log in self.logs:
            log.close()
        (self.destination / "ambient-end.json").write_text(json.dumps({"time_unix": time.time(), "loadavg": Path("/proc/loadavg").read_text().strip(), "cpu_count": os.cpu_count()}, indent=2)+"\n")
        print(f"CLEAN machine={socket.gethostname()} pids={','.join(str(p.pid) for p in self.children)}", flush=True)


def wait_for(predicate, timeout=25):
    """Bound readiness waits and propagate failed startup instead of hanging."""
    end = time.monotonic() + timeout
    while not predicate():
        if time.monotonic() > end:
            raise TimeoutError("Private probe startup timed out")
        time.sleep(.05)


def compositor(processes, width, height, intel=False):
    """Reuse the established integration harness's headless EGL KWin setup."""
    invocation = ["kwin_wayland", "--virtual", "--width", str(width), "--height", str(height),
                  "--output-count", "1", "--socket", "porta-probe", "--no-lockscreen", "--no-kactivities"]
    if intel and len(list(Path("/dev/dri").glob("renderD*"))) > 1:
        # KWin's virtual backend picks the first DRM device, ignoring the DRM
        # backend's KWIN_DRM_DEVICES setting. On hybrid systems it may pick
        # NVIDIA, which has no working VAAPI driver. Restrict device discovery
        # only inside this compositor's unprivileged mount namespace.
        nodes = [p for p in Path("/dev/dri").iterdir() if (p.name.startswith("renderD") or re.fullmatch(r"card\d+", p.name))
                 and (Path("/sys/class/drm") / p.name / "device/vendor").read_text().strip() == "0x8086"]
        assert nodes and shutil.which("bwrap"), "Intel hybrid probe needs bubblewrap"
        temporary = str(Path(os.environ["XDG_RUNTIME_DIR"]).parent)
        wrapper = ["bwrap", "--die-with-parent", "--ro-bind", "/", "/", "--dev-bind", "/dev", "/dev", "--tmpfs", "/dev/dri", "--bind", temporary, temporary]
        for node in nodes:
            wrapper.extend(["--dev-bind", str(node), str(node)])
        invocation = wrapper + ["--"] + invocation
        print("COMPOSITOR_GPU private_intel_nodes=" + ",".join(str(p) for p in nodes), flush=True)
    kwin = processes.start("kwin", invocation)
    import dbus
    bus = dbus.SessionBus()
    def ready():
        assert kwin.poll() is None, "KWin exited; inspect kwin.log"
        return (Path(os.environ["XDG_RUNTIME_DIR"]) / "porta-probe").is_socket() and bus.name_has_owner("org.kde.KWin")
    wait_for(ready)


def host_inner(args, destination):
    """Serve a disposable test host bound solely to the chosen network address."""
    pin = sys.stdin.readline().strip()
    assert re.fullmatch(r"\d{4}", pin)
    processes = Processes(destination)
    try:
        processes.start("pipewire", ["pipewire"])
        processes.start("policy", ["wireplumber", "--profile", "policy"])
        compositor(processes, 1280, 720, intel=args.encoder == "vaapi")
        scene_env = os.environ.copy()
        if args.quality_source:
            scene_env["PORTA_QUALITY_SOURCE"] = args.quality_source
        processes.start("scene", [args.scene_binary], env=scene_env)
        state = Path(os.environ["XDG_CONFIG_HOME"]) / "porta/host"
        state.mkdir(parents=True)
        apps = state / "apps.json"
        apps.write_text(json.dumps({"env": {}, "apps": [{"name": "Probe", "cmd": "", "auto-detach": True}]}))
        config = state / "host.conf"
        nvenc_options = "" if args.nvenc_defaults else (
            f"nvenc_preset = {args.nvenc_preset}\n"
            f"nvenc_twopass = {args.nvenc_twopass}\n"
            f"nvenc_spatial_aq = {'enabled' if args.nvenc_spatial_aq else 'disabled'}\n")
        config.write_text(f"""port = {args.port}
bind_address = {args.address}
address_family = ipv4
upnp = disabled
system_tray = disabled
capture = kwin
encoder = {args.encoder}
virtual_display = enabled
virtual_display_mode = exclusive
virtual_display_restore_delay = 0
virtual_display_reduce_effects = enabled
file_apps = {apps}
file_state = {state / 'state.json'}
credentials_file = {state / 'web.json'}
pkey = {state / 'key.pem'}
cert = {state / 'cert.pem'}
log_path = {destination / 'trace.log'}
min_log_level = info
{nvenc_options}hevc_mode = 2
av1_mode = {2 if args.encoder == 'nvenc' or args.av1_host else 1}
gamepad = disabled
native_pen_touch = disabled
""")
        host = processes.start("host", [args.host_binary, str(config), "-0"], stdin=subprocess.PIPE, text=True)
        host.stdin.write(pin + "\n")
        host.stdin.flush()
        pin = None
        def ready():
            assert host.poll() is None, "Test host exited; inspect host.log"
            try:
                with urllib.request.urlopen(f"http://{args.address}:{args.port}/serverinfo", timeout=.5) as response:
                    return response.status == 200
            except OSError:
                return False
        wait_for(ready, 60)
        print(f"READY address={args.address} port={args.port} ports={args.port-5},{args.port},{args.port+1},{args.port+9},{args.port+10},{args.port+11},{args.port+21}", flush=True)
        sys.stdin.readline()  # parent owns lifetime; EOF also means stop
        return 0
    finally:
        processes.close()


def client_stream_command(args, target):
    """Build the invocation, optionally leaving codec/chroma/quality automatic."""
    command = [args.client_binary, "stream", target, "Probe", "--resolution", f"{args.width}x{args.height}",
               "--fps", str(args.fps), "--display-mode", "fullscreen", "--no-vsync", "--no-frame-pacing",
               "--no-keep-awake", "--no-performance-overlay", "--no-hdr", "--quit-after"]
    if not args.client_defaults:
        command += ["--bitrate", str(args.bitrate), "--video-codec",
                    {"h264": "H.264", "hevc": "HEVC", "av1": "AV1"}[args.codec],
                    "--video-decoder", "hardware", "--yuv444" if args.yuv444 else "--no-yuv444"]
    return command


def client_inner(args, destination):
    """Pair and stream through the real hardware decoder/EGL renderer privately."""
    pin = sys.stdin.readline().strip()
    assert re.fullmatch(r"\d{4}", pin)
    processes = Processes(destination)
    try:
        compositor(processes, args.width, args.height, intel=True)
        command(["kscreen-doctor", f"output.Virtual-0.addCustomMode.{args.width}.{args.height}.{args.fps*1000}.reduced"])
        display_state = json.loads(command(["kscreen-doctor", "-j"]))
        output = next(o for o in display_state["outputs"] if o["name"] == "Virtual-0")
        mode = next(m for m in output["modes"] if m["size"] == {"width": args.width, "height": args.height} and abs(m["refreshRate"]-args.fps)<.002)
        command(["kscreen-doctor", f"output.Virtual-0.mode.{mode['id']}"])
        (destination / "display.json").write_text(command(["kscreen-doctor", "-j"]))
        # Avoid real microphones/cameras, touchpads (desktop gestures read evdev)
        # and the installed host control helper.
        # All settings and pairings are private, and removed by node().
        settings = Path(os.environ["XDG_CONFIG_HOME"]) / "Porta"
        settings.mkdir()
        (settings / "Porta.conf").write_text("[General]\nmicrophone=false\ncamera=false\nkeepawake=false\nperformanceoverlay=false\ndesktopgestures=false\n")
        target = f"{args.address}:{args.port}"
        pairing = subprocess.run([args.client_binary, "pair", target, "--pin", pin],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=90)
        pin = None
        assert pairing.returncode == 0, "Private pairing failed (output discarded to protect PIN)"
        print("PAIRED private_test_state_only", flush=True)
        env = os.environ.copy()
        env["PORTA_QUALITY_STATS"] = str(destination / "video-bytes.csv")
        if args.quality_capture:
            env["PORTA_QUALITY_CAPTURE"] = str(destination)
        if not args.control_seconds or args.control_readback:
            env.update(PORTA_LATENCY_PROBE=str(destination / "events.csv"), PORTA_LATENCY_PROBE_EVENTS=str(args.events))
            if args.control_seconds:
                env["PORTA_LATENCY_PROBE_PASSIVE"] = "1"
        # A fresh minimal /dev (plus only the GPU nodes) means the private
        # client cannot open or even enumerate physical keyboards, touchpads,
        # gamepads or hidraw devices.
        assert shutil.which("bwrap"), "The private client needs bubblewrap for input-device isolation"
        isolation = ["bwrap", "--die-with-parent", "--dev-bind", "/", "/", "--dev", "/dev",
                     "--dev-bind", "/dev/dri", "/dev/dri", "--"]
        stream_command = client_stream_command(args, target)
        (destination / "client-command.json").write_text(json.dumps(stream_command, indent=2) + "\n")
        client = processes.start("client", isolation + stream_command, env=env)
        deadline = time.monotonic()+20
        while client.poll() is None and time.monotonic()<deadline:
            text = (destination / "client.log").read_text()
            if "force hardware decoding setting are not compatible" in text:
                raise RuntimeError("Requested codec unavailable through the hardware decoder; see client.log")
            if "Renderer 'EGL/GLES' with 'VAAPI' backend chosen" in text:
                break
            time.sleep(.1)
        if args.control_seconds:
            time.sleep(args.control_seconds)
            # Signal Porta itself, not bubblewrap: killing the wrapper would
            # kill the client through --die-with-parent, skipping its graceful
            # shutdown and session summary.
            inner = Path(f"/proc/{client.pid}/task/{client.pid}/children").read_text().split()
            assert inner, "Sandboxed client process not found"
            for pid in inner:
                os.kill(int(pid), signal.SIGTERM)
        status = client.wait(timeout=45 + args.events * .3)
        summary = Path(os.environ["XDG_CACHE_HOME"]) / "porta/last-session.log"
        if summary.exists():
            shutil.copy2(summary, destination / "last-session.log")
        assert status == 0, f"Client exited {status}; see client.log"
        return 0
    finally:
        processes.close()


def node(args):
    """Wrap a node in a temporary runtime and private DBus session/process group."""
    destination = Path(args.output).resolve()
    destination.mkdir(parents=True, exist_ok=True, mode=0o700)
    # The owner record lets a supervisor stop this exact node after SSH loss.
    (destination.parent / "node-owner.json").write_text(json.dumps({
        "pid": os.getpid(), "output": str(destination), "script": str(Path(__file__).resolve())}) + "\n")
    pin = sys.stdin.readline()
    assert re.fullmatch(r"\d{4}\n", pin), "Missing private pairing pipe"
    with tempfile.TemporaryDirectory(prefix="porta-probe-") as temporary:
        directory = Path(temporary)
        child_args = [sys.executable, str(Path(__file__).resolve()), *sys.argv[1:]]
        child_args[child_args.index("--node")] = "--inner"
        session_log = (destination / "session.log").open("w")
        # No service activation in disposable desktop sessions. Standard session
        # configs can start real KDE helpers that notify the user's desktop.
        bus_config = directory / "dbus.conf"
        bus_config.write_text('<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen>'
                              '<auth>EXTERNAL</auth><policy context="default">'
                              '<allow send_destination="*"/><allow receive_sender="*"/>'
                              '<allow own="*"/></policy></busconfig>')
        child = subprocess.Popen(["dbus-run-session", "--config-file=" + str(bus_config), "--", *child_args], env=private_env(directory),
                                 cwd=temporary, start_new_session=True, stderr=session_log, stdin=subprocess.PIPE, text=True)
        print(f"SESSION machine={socket.gethostname()} pid={child.pid} cwd={temporary}", flush=True)
        child.stdin.write(pin)
        child.stdin.flush()
        try:
            lifetime = 120 + args.events * .4
            end = time.monotonic() + lifetime
            wall_end = time.time() + lifetime
            while child.poll() is None:
                if time.monotonic() >= end or time.time() >= wall_end:
                    raise TimeoutError("Private node lifetime exceeded")
                if select.select([sys.stdin], [], [], .2)[0]:
                    # Explicit stop or EOF: never leave a detached SSH trial.
                    sys.stdin.readline()
                    return 143
            return child.returncode
        finally:
            # A supervisor and systemd may deliver the same stop concurrently.
            # Finish owned group cleanup despite a repeated termination signal.
            for sig in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
                signal.signal(sig, signal.SIG_IGN)
            try:
                os.killpg(child.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
            try:
                child.wait(timeout=8)
            except subprocess.TimeoutExpired:
                os.killpg(child.pid, signal.SIGKILL)
                child.wait(timeout=3)
            # DBus-activated private portals may outlive the session leader.
            # The group is uniquely task-owned; finish their shutdown too.
            time.sleep(.25)
            try:
                os.killpg(child.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            session_log.close()
            print(f"GROUP_CLEAN machine={socket.gethostname()} pgid={child.pid}", flush=True)


def request_stop(processes):
    """Ask every live node to stop before waiting on any of them.

    A real stream must not wait behind the other machine's SSH and copy timeouts.
    """
    for process in processes:
        if process is not None and process.poll() is None:
            try:
                process.stdin.write("stop\n")
                process.stdin.flush()
            except (BrokenPipeError, ValueError):
                pass


def copy_local_runtime(base, destination):
    """Copy evidence, then remove this role and its now-empty token directory."""
    if (base / "artifacts").exists():
        shutil.copytree(base / "artifacts", destination, dirs_exist_ok=True)
    shutil.rmtree(base)
    try:
        base.parent.rmdir()
    except OSError as error:
        if error.errno != errno.ENOTEMPTY:
            raise


def percentiles(values):
    """Nearest-rank percentiles, milliseconds; never interpolate sparse tails."""
    import math
    values = sorted(values)
    return {"n": len(values), **{p: round(values[max(0, math.ceil(q*len(values))-1)], 4) if values else None
            for p, q in (("p50", .5), ("p95", .95), ("p99", .99))}}


def validate_encoder(destination, parameters):
    """A codec match cannot distinguish NVENC from silent software fallback."""
    text = (destination / "host/host.log").read_text(errors="replace")
    encoders = re.findall(r"Creating encoder \[([^\]]+)\]", text)
    expected = {"nvenc": {"h264": "h264_nvenc", "hevc": "hevc_nvenc", "av1": "av1_nvenc"},
                "vaapi": {"h264": "h264_vaapi", "hevc": "hevc_vaapi", "av1": "av1_vaapi"}}
    assert encoders and encoders[-1] == expected[parameters["encoder"]][parameters["codec"]], \
        f"Requested host encoder unavailable; final encoder was {encoders[-1] if encoders else 'missing'}"


def video_statistics(destination):
    """Steady-state encode durations and measured elementary-stream bitrate."""
    frames = {}
    text = (destination / "host/trace.log").read_text(errors="replace")
    for stage, timestamp, frame in re.findall(r"HOST_LATENCY stage=(encode|encoded) origin_ns=\d+ now_ns=(\d+) frame=(\d+)", text):
        frames.setdefault(int(frame), {})[stage] = int(timestamp)
    start = min((f["encode"] for f in frames.values() if "encode" in f), default=0) + 10_000_000_000
    durations = [(f["encoded"] - f["encode"]) / 1e6 for f in frames.values()
                 if f.get("encode", 0) >= start and "encoded" in f]
    output = {"host_encode_ms": percentiles(durations), "bitrate_endpoint": "received compressed video payload, excludes UDP/FEC/audio"}
    output["host_encode_ms"]["mean"] = sum(durations) / len(durations) if durations else None
    path = destination / "client/video-bytes.csv"
    if path.exists():
        with path.open() as file:
            rows = [tuple(map(int, row)) for row in csv.reader(file)]
        if rows:
            steady = [r for r in rows if r[0] >= rows[0][0] + 10_000_000]
            seconds = (steady[-1][0] - steady[0][0]) / 1e6 if len(steady) > 1 else 0
            output.update(real_mbps=sum(r[2] for r in steady[1:]) * 8 / seconds / 1e6 if seconds else None,
                          measured_seconds=seconds, received_video_frames=len(steady))
    (destination / "video-statistics.json").write_text(json.dumps(output, indent=2) + "\n")
    return output


def negotiated_format(client_log, parameters):
    formats = re.findall(r"Video stream is (\d+)x(\d+)x(\d+) \(format (0x[\da-fA-F]+)\)", client_log)
    assert formats, "No negotiated stream format"
    width, height, fps, video_format = formats[-1]
    assert (int(width), int(height), int(fps)) == (parameters["width"], parameters["height"], parameters["fps"]), "Negotiated mode differs from requested mode"
    expected = {"h264": 1, "hevc": 0x100, "av1": 0x1000}[parameters["codec"]]
    if parameters.get("yuv444"):
        expected = {"h264": 4, "hevc": 0x400, "av1": 0x4000}[parameters["codec"]]
    assert int(video_format, 16) == expected, f"Requested codec unavailable; negotiated {video_format}"
    assert "Renderer 'EGL/GLES' with 'VAAPI' backend chosen" in client_log, "Not the required hardware VAAPI→EGL path"
    return video_format


def summarize(destination):
    """Join by event and video-frame identity, never by cross-machine time."""
    with (destination / "client/events.csv").open() as file:
        rows = list(csv.DictReader(file))
    parameters = json.loads((destination / "parameters.json").read_text())
    client_log = (destination / "client/client.log").read_text()
    video_format = negotiated_format(client_log, parameters)
    assert rows and all(r["status"] == "ok" for r in rows), "Missing marker or probe timeout; not a valid run"
    assert len(rows) == parameters["events"], "Incomplete event trial"
    assert [int(r["event"]) for r in rows] == list(range(1, len(rows)+1)), "Missing or duplicate client event IDs"
    assert all(int(r["marker"]) == (0xc35a0000 | int(r["event"])) for r in rows), "Wrong rendered marker sequence"
    host_text = (destination / "host/scene.log").read_text()
    inputs = [(int(n), v, int(t)) for n, v, t in re.findall(r"PROBE_INPUT event=(\d+) variant=(\w+) receive_ns=(\d+)", host_text)]
    assert len(inputs) >= len(rows), f"Host/client event counts differ: {len(inputs)} vs {len(rows)}"
    for row, (n, variant, _) in zip(rows, inputs):
        assert int(row["event"]) == n and row["variant"] == variant, "Host/client sequence mismatch"
        times = [int(row[k]) for k in ("send_us", "receive_us", "enqueue_us", "decode_us", "render_start_us", "read_start_us", "render_complete_us", "swap_return_us")]
        assert times == sorted(times), f"Client milestone ordering failed: {times}"
    stages = [("input_to_render", "send_us", "render_complete_us"), ("input_to_first_packet", "send_us", "receive_us"),
              ("receive_assemble", "receive_us", "enqueue_us"), ("decode_submit_complete", "enqueue_us", "decode_us"),
              ("client_frame_queue", "decode_us", "render_start_us"), ("render_gpu_complete", "render_start_us", "render_complete_us"),
              ("readback_wait", "read_start_us", "render_complete_us"), ("input_api", "send_us", "send_return_us"),
              ("swap_after_complete", "render_complete_us", "swap_return_us")]
    output = {"endpoint": "client GPU readback before swap, not physical photons", "client_clock": "LiGetMicroseconds", "variants": {}, "negotiated_format": video_format, "parameters": parameters}
    output["ignored_teardown_inputs"] = len(inputs)-len(rows)
    scene_version = re.search(r"SCENE version=(\d+)", host_text)
    output["scene_version"] = int(scene_version[1]) if scene_version else 1
    interval = int(rows[-1]["receive_us"])-int(rows[0]["receive_us"])
    output["observed_frame_index_fps"] = round((int(rows[-1]["frame"])-int(rows[0]["frame"]))*1e6/interval, 3) if interval else None
    output["event_trial_duration_s"] = (int(rows[-1]["render_complete_us"])-int(rows[0]["send_us"]))/1e6
    for variant in ("keyboard", "click", "move"):
        group = [r for r in rows if r["variant"] == variant]
        output["variants"][variant] = {label: percentiles([(int(r[b])-int(r[a]))/1000 for r in group]) for label, a, b in stages}
    trace = (destination / "host/trace.log").read_text()
    assert f" {parameters['width']}x{parameters['height']}@{parameters['fps']} " in trace, "Host virtual output did not establish the requested mode"
    display_state = json.loads((destination / "client/display.json").read_text())
    client_output = next(o for o in display_state["outputs"] if o["name"] == "Virtual-0")
    active = next(m for m in client_output["modes"] if m["id"] == client_output["currentModeId"])
    assert abs(active["refreshRate"]-parameters["fps"])<.002, "Private client output refresh mismatch"
    frames = {}
    ids = {}
    captures = {}
    for stage, origin, now, frame in re.findall(r"HOST_LATENCY stage=(\w+) origin_ns=(\d+) now_ns=(\d+) frame=(\d+)", trace):
        origin, now, frame = int(origin), int(now), int(frame)
        if frame:
            frames.setdefault(frame, {})[stage] = now
            ids[frame] = origin
        elif stage == "captured":
            captures.setdefault(origin, []).append(now)
    # One producer timestamp can be encoded repeatedly. Never overwrite stages
    # of the observed frame with those of a later repeat of that same buffer.
    for frame, row in frames.items():
        preceding = [t for t in captures.get(ids[frame], []) if t <= row.get("convert", 0)]
        if preceding:
            row["captured"] = max(preceding)
    if len(inputs)>len(rows):
        last = int(rows[-1]["frame"])
        assert all(t > frames[last]["sent"] for _, _, t in inputs[len(rows):]), "Extra input before final response"
    commits = {int(n): int(t) for n, t in re.findall(r"PROBE_COMMIT event=(\d+) receive_ns=\d+ commit_ns=(\d+)", host_text)}
    assert all(int(r["event"]) in commits for r in rows), "Missing actual wl_surface.commit evidence"
    output["unusable_host_origin_events"] = []
    for row in rows:
        event, frame = int(row["event"]), int(row["frame"])
        if frame in ids and ids[frame] < commits[event]:
            output["unusable_host_origin_events"].append({"event": event, "frame": frame,
                "origin_before_commit_ms": (commits[event]-ids[frame])/1e6,
                "origin_ns": ids[frame], "commit_ns": commits[event],
                "raw_host_milestones": dict(frames.get(frame, {}))})
            # Exact marker identity still establishes the client E2E sample.
            # This producer timestamp cannot establish that frame's capture
            # interval; do not manufacture a cross-machine or negative stage.
            ids.pop(frame)
            frames[frame].pop("captured", None)
    with (destination / "host-stages.csv").open("w", newline="") as file:
        writer = csv.writer(file)
        columns = ["captured", "convert", "encode", "encoded", "packetize", "sent"]
        writer.writerow(["event", "variant", "frame", "application_receive_ns", "commit_ns", "dequeue_ns", *[c+"_ns" for c in columns]])
        for row in rows:
            event, frame = int(row["event"]), int(row["frame"])
            origin = ids.get(frame)
            marks = [origin if origin else ""] + [frames.get(frame, {}).get(c, "") for c in columns]
            known = [t for t in marks if t != ""]
            assert known == sorted(known), "Non-monotonic host pipeline milestones"
            writer.writerow([event, row["variant"], frame, inputs[event-1][2], commits[event], *marks])
    host_stages = [("capture_wait", None, "captured"), ("capture_to_convert", "captured", "convert"),
                   ("convert", "convert", "encode"), ("encode", "encode", "encoded"), ("host_queue", "encoded", "packetize"),
                   ("packetize_send", "packetize", "sent"), ("dequeue_to_sent", None, "sent")]
    output["host"] = {}
    for variant in ("keyboard", "click", "move"):
        matched = [(int(r["frame"]), inputs[int(r["event"])-1][2]) for r in rows if r["variant"] == variant]
        output["host"][variant] = {label: percentiles([(frames[f][b]-(frames[f][a] if a else ids[f]))/1e6
                         for f, _ in matched if f in frames and b in frames[f] and
                         ((a is None and f in ids) or (a is not None and a in frames[f]))]) for label, a, b in host_stages}
        output["host"][variant]["application_receive_to_dequeue"] = percentiles([(ids[f]-t)/1e6 for f, t in matched if f in ids and ids[f] >= t])
    for variant in ("keyboard", "click", "move"):
        group = [r for r in rows if r["variant"] == variant]
        output["host"][variant]["application_receive_to_commit"] = percentiles([(commits[int(r["event"])]-inputs[int(r["event"])-1][2])/1e6 for r in group])
        output["host"][variant]["commit_to_dequeue"] = percentiles([(ids[int(r["frame"]) ]-commits[int(r["event"])])/1e6 for r in group if int(r["frame"]) in ids])
        # Difference of elapsed durations, never a difference of clock epochs.
        # Includes both network legs and input dispatch before app receive.
        # Last-send vs first-receive ordering understates this by at most that
        # frame's packetize/send duration; it is not a one-way network estimate.
        output["variants"][variant]["combined_transport_dispatch_residual"] = percentiles([
            (int(r["receive_us"])-int(r["send_us"]))/1000 -
            (frames[int(r["frame"])]["sent"]-inputs[int(r["event"])-1][2])/1e6
            for r in group if int(r["frame"]) in frames and "sent" in frames[int(r["frame"])]])
    (destination / "summary.json").write_text(json.dumps(output, indent=2) + "\n")
    print(json.dumps({v: t["input_to_render"] for v, t in output["variants"].items()}), flush=True)
    return output


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="torre")
    parser.add_argument("--client", default="galaxybook")
    parser.add_argument("--address", help="Host LAN/Tailscale address (required; listener binds only here)")
    parser.add_argument("--port", type=int, default=48989)
    parser.add_argument("--encoder", choices=("nvenc", "vaapi"), default="nvenc")
    parser.add_argument("--av1-host", action="store_true")
    parser.add_argument("--host-binary", default=str(HERE.parents[2] / "cmake-build-kwin/porta-host"))
    parser.add_argument("--client-binary", default=str(Path.home() / ".cache/porta/latency-client/app/porta"))
    parser.add_argument("--scene-binary", default=str(SCRATCH / "scene/porta-latency-scene"))
    parser.add_argument("--codec", choices=("av1", "hevc", "h264"), default="hevc")
    parser.add_argument("--nvenc-preset", type=int, choices=range(1, 8), default=1)
    parser.add_argument("--nvenc-twopass", choices=("disabled", "quarter_res", "full_res"), default="disabled")
    parser.add_argument("--nvenc-spatial-aq", action="store_true")
    parser.add_argument("--nvenc-defaults", action="store_true", help="Omit NVENC overrides to verify compiled defaults")
    parser.add_argument("--yuv444", action="store_true")
    parser.add_argument("--client-defaults", action="store_true",
                        help="Use client codec, chroma, decoder and automatic bitrate defaults; codec/yuv444 specify expected results only")
    parser.add_argument("--quality-source", help="Test-only raw BGRA desktop texture (host-local)")
    parser.add_argument("--quality-capture", action="store_true", help="Dump client video frames; use only in separate passive trials")
    parser.add_argument("--fps", type=int, choices=(60, 120), default=120)
    parser.add_argument("--bitrate", type=int, default=80000)
    parser.add_argument("--width", type=int, default=2880)
    parser.add_argument("--height", type=int, default=1800)
    parser.add_argument("--events", type=int, default=600, help="Interleaved keyboard/click/move; 600 = 200 each")
    parser.add_argument("--control-seconds", type=int, default=0, help="Passive render-overhead control instead of E2E events")
    parser.add_argument("--control-readback", action="store_true", help="Enable probe readback during the passive control")
    parser.add_argument("--output", required=True)
    parser.add_argument("--node", choices=("host", "client"), help=argparse.SUPPRESS)
    parser.add_argument("--inner", choices=("host", "client"), help=argparse.SUPPRESS)
    args = parser.parse_args()
    if not args.address or not 1024 < args.port <= 65514 or args.port == 47989 or not 0 < args.events < 65536:
        parser.error("Require --address, a private non-default base port (1025..65514), and 1..65535 events")
    if args.quality_capture and not args.control_seconds:
        parser.error("Quality captures perturb rendering; require a separate --control-seconds run")
    if not args.inner:
        def interrupted(signum, frame):
            raise SystemExit(128 + signum)
        for signum in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            signal.signal(signum, interrupted)
    if args.node:
        return node(args)
    if args.inner:
        return host_inner(args, Path(args.output)) if args.inner == "host" else client_inner(args, Path(args.output))
    return pair(args)


def pair(args):
    """Deploy task-owned binaries, run a pair and always stop both nodes."""
    # Keep experiments out of the user's real host sessions. This check runs
    # inside the caller's flock, immediately before any private node is started.
    local_host = args.host in ("torre", "localhost", socket.gethostname())
    status_args = ["env", f"XDG_RUNTIME_DIR=/run/user/{os.getuid()}", "porta-hostctl", "status", "--json"]
    status_command = status_args if local_host else ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8", args.host, shlex.join(status_args)]
    status = json.loads(command(status_command))
    assert status.get("clients") == [], "Installed host has a real client; defer this experiment"
    destination = Path(args.output).resolve()
    destination.mkdir(parents=True, exist_ok=False, mode=0o700)
    scene = Path(args.scene_binary)
    source = HERE / "porta_latency_scene.c"
    scene_sources = (source, HERE / "porta_quality_scene.h")
    if not scene.exists() or scene.stat().st_mtime < max(p.stat().st_mtime for p in scene_sources):
        scene.parent.mkdir(parents=True, exist_ok=True)
        protocol = "/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml"
        subprocess.run(["wayland-scanner", "client-header", protocol, str(scene.parent / "xdg-shell.h")], check=True)
        subprocess.run(["wayland-scanner", "private-code", protocol, str(scene.parent / "xdg-shell.c")], check=True)
        compiler = ["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(scene.parent), str(source), str(scene.parent / "xdg-shell.c"), "-lwayland-client", "-o", str(scene)]
        heavy = Path.home() / ".local/bin/heavy"
        subprocess.run(([str(heavy)] if heavy.exists() else []) + compiler, check=True, timeout=300)
    (destination / "parameters.json").write_text(json.dumps(vars(args), indent=2) + "\n")
    token = re.sub(r"[^A-Za-z0-9_.-]", "_", destination.name) + "-" + str(os.getpid())
    nodes = []
    pin = f"{random.SystemRandom().randrange(10000):04d}"
    try:
        for role, machine in (("host", args.host), ("client", args.client)):
            local = machine in ("torre", "localhost", socket.gethostname())
            base = SCRATCH / token / role
            binary = Path(args.host_binary if role == "host" else args.client_binary)
            if local:
                (base / "artifacts").mkdir(parents=True, mode=0o700)
            else:
                command(["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8", machine, shlex.join(["mkdir", "-p", "--", str(base / "artifacts")])])
                nodes.append((role, machine, local, base, None))
                files = [str(binary), str(__file__)] + ([str(scene)] if role == "host" else [])
                subprocess.run(["scp", "-q", *files, f"{machine}:{base}/"], check=True, timeout=60)
            if local:
                nodes.append((role, machine, local, base, None))
            (destination / "runtime-ownership.json").write_text(json.dumps([
                {"role": r, "machine": m, "local": l, "base": str(b), "launcher_pid": p.pid if p else None}
                for r, m, l, b, p in nodes], indent=2) + "\n")
            node_script = str(Path(__file__).resolve()) if local else str(base / Path(__file__).name)
            node_binary = str(binary) if local else str(base / binary.name)
            node_args = ["python3", node_script, "--node", role, "--address", args.address, "--port", str(args.port),
                         "--encoder", args.encoder, "--codec", args.codec, "--fps", str(args.fps), "--bitrate", str(args.bitrate),
                         "--width", str(args.width), "--height", str(args.height), "--events", str(args.events),
                         "--output", str(base / "artifacts"), "--" + role + "-binary", node_binary]
            node_args.extend(["--nvenc-preset", str(args.nvenc_preset), "--nvenc-twopass", args.nvenc_twopass])
            if args.nvenc_spatial_aq:
                node_args.append("--nvenc-spatial-aq")
            if args.nvenc_defaults:
                node_args.append("--nvenc-defaults")
            if args.yuv444:
                node_args.append("--yuv444")
            if args.client_defaults:
                node_args.append("--client-defaults")
            if args.quality_source and role == "host":
                assert local, "Quality source must be local to the test host"
                node_args.extend(["--quality-source", args.quality_source])
            if args.quality_capture and role == "client":
                node_args.append("--quality-capture")
            if role == "host":
                node_args.extend(["--scene-binary", str(scene) if local else str(base / scene.name)])
            if args.av1_host:
                node_args.append("--av1-host")
            if args.control_seconds:
                node_args.extend(["--control-seconds", str(args.control_seconds)])
            if args.control_readback:
                node_args.append("--control-readback")
            invocation = node_args if local else ["ssh", "-o", "BatchMode=yes", "-o", "ServerAliveInterval=3",
                "-o", "ServerAliveCountMax=2", machine, shlex.join(["timeout", "--signal=TERM", "--kill-after=15s", "420s", *node_args])]
            process = subprocess.Popen(invocation, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1, start_new_session=True)
            process.stdin.write(pin + "\n")
            process.stdin.flush()
            nodes[-1] = (role, machine, local, base, process)
            (destination / "runtime-ownership.json").write_text(json.dumps([
                {"role": r, "machine": m, "local": l, "base": str(b), "launcher_pid": p.pid if p else None}
                for r, m, l, b, p in nodes], indent=2) + "\n")
            if role == "host":
                end = time.monotonic() + 90
                pending = ""
                while True:
                    assert time.monotonic() < end, "Host readiness timeout"
                    if select.select([process.stdout], [], [], 1)[0]:
                        data = os.read(process.stdout.fileno(), 16384).decode()
                        assert data, "Host node exited before READY"
                        print(data, end="", flush=True)
                        pending += data
                        if "\nREADY " in "\n" + pending:
                            break
            else:
                for line in process.stdout:
                    print(line.rstrip(), flush=True)
                assert process.wait(timeout=10) == 0, "Client node failed"
        return_code = 0
    finally:
        for sig in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
            signal.signal(sig, signal.SIG_IGN)
        cleanup_errors = []
        request_stop(process for _, _, _, _, process in nodes)
        for role, machine, local, base, process in reversed(nodes):
            try:
                if process is not None and process.poll() is None:
                    try:
                        output, _ = process.communicate(timeout=15)
                        print(output, end="", flush=True)
                    except subprocess.TimeoutExpired:
                        process.terminate()
                        try:
                            process.wait(timeout=10)
                        except subprocess.TimeoutExpired:
                            process.kill()
                            process.wait(timeout=3)
                if local:
                    copy_local_runtime(base, destination / role)
                else:
                    # A disconnected launcher may have left its remote node alive.
                    # Verify its exact output path before signalling that PID only.
                    stop_code = ("import json,os,pathlib,signal,time\n"
                        "b=pathlib.Path(" + repr(str(base)) + ")\n"
                        "f=b/'node-owner.json'; d=json.loads(f.read_text()) if f.exists() else {}\n"
                        "p=d.get('pid',0); c=pathlib.Path('/proc')/str(p)/'cmdline'\n"
                        "def owned():\n"
                        " try: return p>1 and str(b/'artifacts').encode() in c.read_bytes().split(bytes([0]))\n"
                        " except FileNotFoundError: return False\n"
                        "if owned(): os.kill(p,signal.SIGTERM)\n"
                        "end=time.monotonic()+15\n"
                        "while owned() and time.monotonic()<end: time.sleep(.1)\n"
                        "assert not owned(), 'Remote node did not finish cleanup'\n")
                    command(["ssh", "-o", "ConnectTimeout=8", "-o", "BatchMode=yes", machine,
                             shlex.join(["python3", "-c", stop_code])])
                    subprocess.run(["scp", "-q", "-o", "ConnectTimeout=8", "-r", f"{machine}:{base}/artifacts",
                                    str(destination / role)], timeout=60, check=True)
                    command(["ssh", "-o", "ConnectTimeout=8", "-o", "BatchMode=yes", machine,
                             shlex.join(["python3", "-c", "import pathlib,shutil; b=pathlib.Path(" + repr(str(base)) + "); "
                                 "shutil.rmtree(b); "
                                 "b.parent.rmdir() if not any(b.parent.iterdir()) else None"])])
                print(f"RUNTIME_CLEAN machine={machine} base={base}", flush=True)
            except Exception as error:
                # Keep ownership evidence and continue cleaning the other node.
                cleanup_errors.append({"role": role, "machine": machine, "local": local, "base": str(base), "error": str(error)})
                print(f"CLEANUP_PENDING machine={machine} base={base} error={error}", flush=True)
        (destination / "cleanup-pending.json").write_text(json.dumps(cleanup_errors, indent=2) + "\n")
        if cleanup_errors:
            raise RuntimeError("Runtime cleanup incomplete; see cleanup-pending.json")
    final_status = json.loads(command(status_command))
    assert final_status.get("clients") == [], "Real client started on the installed host; discard this experiment"
    if args.control_seconds:
        validate_encoder(destination, vars(args))
        video_statistics(destination)
        negotiated_format((destination / "client/client.log").read_text(), vars(args))
        if args.quality_capture:
            assert len(list((destination / "client").glob("quality-*.png"))) == 8, \
                "Missing quality captures; build the client app with DEFINES+=PORTA_QUALITY_PROBE"
        summary = json.loads((destination / "client/last-session.log").read_text())
        assert summary.get("backend") == "VAAPI" and summary.get("renderer") == "EGL/GLES", "Overhead control did not use VAAPI→EGL"
        (destination / "summary.json").write_text(json.dumps(summary, indent=2)+"\n")
        print(json.dumps(summary), flush=True)
    else:
        validate_encoder(destination, vars(args))
        video_statistics(destination)
        summarize(destination)
    return return_code


if __name__ == "__main__":
    sys.exit(main())
