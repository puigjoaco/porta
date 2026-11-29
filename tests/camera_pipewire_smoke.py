#!/usr/bin/env python3
"""Run camera_pipewire_test on synthetic video, never the desktop's PipeWire.

Usage: python3 tests/camera_pipewire_smoke.py /absolute/path/camera_pipewire_test
Requires PipeWire's videotestsrc SPA plugin, WirePlumber and dbus-run-session.
Logs stay under ~/.cache/agent-scratch/porta/camera-pipewire-smoke/.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def smoke(binary):
    scratch = Path.home() / ".cache/agent-scratch/porta/camera-pipewire-smoke"
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="runtime-", dir=scratch) as temporary:
        root = Path(temporary)
        for directory in ["runtime", "config/pipewire/pipewire.conf.d",
                          "config/wireplumber/wireplumber.conf.d", "state", "cache", "data"]:
            (root / directory).mkdir(parents=True, exist_ok=True)
        (root / "runtime").chmod(0o700)
        (root / "synthetic-only").touch()
        (root / "config/wireplumber/wireplumber.conf.d/disable-hardware.conf").write_text("""
wireplumber.profiles = {
 main = {
  monitor.alsa = disabled
  monitor.alsa-midi = disabled
  monitor.bluez = disabled
  monitor.bluez-midi = disabled
  monitor.v4l2 = disabled
  monitor.libcamera = disabled
 }
}
""")
        env = os.environ.copy()
        for key in ["DISPLAY", "WAYLAND_DISPLAY", "XDG_CURRENT_DESKTOP", "PIPEWIRE_REMOTE",
                    "PIPEWIRE_CONFIG_DIR", "PIPEWIRE_CONFIG_NAME", "PIPEWIRE_CONFIG_PREFIX",
                    "WIREPLUMBER_CONFIG_DIR", "WIREPLUMBER_CONFIG_NAME", "WIREPLUMBER_CONFIG_PREFIX"]:
            env.pop(key, None)
        env.update(XDG_RUNTIME_DIR=str(root / "runtime"), PIPEWIRE_RUNTIME_DIR=str(root / "runtime"),
                   XDG_CONFIG_HOME=str(root / "config"), XDG_STATE_HOME=str(root / "state"),
                   XDG_DATA_HOME=str(root / "data"),
                   XDG_CACHE_HOME=str(root / "cache"), PORTA_CAMERA_PRIVATE_ROOT=str(root))

        def command(*args):
            result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=15)
            if result.returncode:
                raise RuntimeError(f"{args[0]} failed ({result.returncode}): {result.stdout}{result.stderr}")
            return result.stdout

        # Portal services activated by our private bus also use the private data
        # directory. Do not update the desktop bus or the systemd user manager.
        command("dbus-update-activation-environment", "XDG_RUNTIME_DIR", "XDG_CONFIG_HOME",
                "XDG_STATE_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME")

        for with_camera in [True, False]:
            mode = "video" if with_camera else "empty"
            source = """
context.spa-libs = { videotestsrc = videotestsrc/libspa-videotestsrc }
context.objects = [
 { factory = spa-node-factory args = {
  factory.name = videotestsrc
  node.name = porta_camera_test
  node.description = "Private synthetic camera"
  media.class = Video/Source
  media.role = Camera
  node.driver = true
  node.param.Props = { live = true patternType = 1 }
 } }
]
""" if with_camera else "context.objects = []\n"
            (root / "config/pipewire/pipewire.conf.d/source.conf").write_text(source)
            processes, logs = [], []

            def launch(program):
                log = (scratch / f"{mode}-{program}.log").open("w")
                logs.append(log)
                processes.append(subprocess.Popen([program], env=env, stdout=log, stderr=subprocess.STDOUT))

            try:
                launch("pipewire")
                for _ in range(50):
                    if (root / "runtime/pipewire-0").exists():
                        break
                    if processes[0].poll() is not None:
                        raise RuntimeError("Private PipeWire exited")
                    time.sleep(0.1)
                else:
                    raise RuntimeError("Private PipeWire socket not ready")
                launch("wireplumber")
                time.sleep(1)
                nodes = json.loads(command("pw-dump"))
                names = [node.get("info", {}).get("props", {}).get("node.name") for node in nodes
                         if node.get("type") == "PipeWire:Interface:Node"]
                expected = {"Dummy-Driver", "Freewheel-Driver"}
                if with_camera:
                    expected.add("porta_camera_test")
                assert set(names) == expected, names
                print("Private nodes:", names, flush=True)
                if with_camera:
                    print(command(binary), end="", flush=True)
                    print(command(binary, "--fail-send"), end="", flush=True)
                    nodes = json.loads(command("pw-dump"))
                    assert not any(node.get("info", {}).get("props", {}).get("media.class") == "Stream/Input/Video"
                                   for node in nodes), "Capture stream leaked after stop"
                    print("Capture nodes removed after stop and send failure", flush=True)
                else:
                    print(command(binary, "--empty"), end="", flush=True)
            finally:
                for process in reversed(processes):
                    if process.poll() is None:
                        process.terminate()
                for process in reversed(processes):
                    try:
                        process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                for log in logs:
                    log.close()


if __name__ == "__main__":
    if len(sys.argv) == 2:
        # A private D-Bus keeps WirePlumber away from the desktop's portal services.
        binary = str(Path(sys.argv[1]).resolve(strict=True))
        subprocess.run(["dbus-run-session", "--", sys.executable, __file__, "--private-bus", binary], check=True)
    elif len(sys.argv) == 3 and sys.argv[1] == "--private-bus":
        smoke(sys.argv[2])
    else:
        raise SystemExit(__doc__)
