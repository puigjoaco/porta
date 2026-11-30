#!/usr/bin/env python3
"""Test OS mute notifications using private PipeWire/Pulse daemons only.

Usage: python3 tests/microphone_pipewire_smoke.py /absolute/path/microphone_mute_test
Requires PipeWire, pipewire-pulse, WirePlumber, pactl and dbus-run-session.
No real devices are discovered or modified. Logs stay under
~/.cache/agent-scratch/porta/microphone-pipewire-smoke/.
"""
import json
import os
from pathlib import Path
import queue
import subprocess
import sys
import tempfile
import threading
import time


def smoke(binary, native_pipewire=False):
    scratch = Path.home() / ".cache/agent-scratch/porta/microphone-pipewire-smoke"
    scratch.mkdir(parents=True, exist_ok=True)
    # AF_UNIX paths (including PipeWire's manager suffix) must fit 108 bytes.
    with tempfile.TemporaryDirectory(prefix="mic-", dir=scratch.parent) as temporary:
        root = Path(temporary)
        for directory in ["runtime", "config/wireplumber/wireplumber.conf.d", "state", "cache", "data"]:
            (root / directory).mkdir(parents=True, exist_ok=True)
        (root / "runtime").chmod(0o700)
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
        for key in list(env):
            if key.startswith(("PIPEWIRE_", "WIREPLUMBER_", "PULSE_", "SDL_")) or key in [
                    "DISPLAY", "WAYLAND_DISPLAY", "XDG_CURRENT_DESKTOP"]:
                env.pop(key, None)
        env.update(XDG_RUNTIME_DIR=str(root / "runtime"), PIPEWIRE_RUNTIME_DIR=str(root / "runtime"),
                   XDG_CONFIG_HOME=str(root / "config"), XDG_STATE_HOME=str(root / "state"),
                   XDG_CACHE_HOME=str(root / "cache"), XDG_DATA_HOME=str(root / "data"),
                   PULSE_SERVER="unix:" + str(root / "runtime/pulse/native"),
                   PULSE_RUNTIME_PATH=str(root / "runtime/pulse"), PULSE_COOKIE=str(root / "cookie"),
                   PORTA_MIC_PRIVATE_ROOT=str(root), DISPLAY="", WAYLAND_DISPLAY="", QT_QPA_PLATFORM="offscreen")
        processes, logs = [], []
        reader = None

        def command(*args):
            result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=15)
            assert result.returncode == 0, (args, result.stdout, result.stderr)
            return result.stdout

        def launch(name):
            log = (scratch / (name + ".log")).open("w")
            logs.append(log)
            process = subprocess.Popen([name], env=env, stdout=log, stderr=subprocess.STDOUT)
            processes.append(process)
            return process

        def wait_socket(path, process):
            for _ in range(100):
                if path.exists(): return
                assert process.poll() is None, f"{process.args} exited"
                time.sleep(0.05)
            raise AssertionError(f"Private socket did not appear: {path}")

        try:
            # Activated services on this private D-Bus must also remain headless
            # and use private state, rather than inheriting the desktop paths.
            command("dbus-update-activation-environment", "XDG_RUNTIME_DIR", "XDG_CONFIG_HOME",
                    "XDG_STATE_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "DISPLAY", "WAYLAND_DISPLAY",
                    "QT_QPA_PLATFORM")
            wait_socket(root / "runtime/pipewire-0", launch("pipewire"))
            launch("wireplumber")
            wait_socket(root / "runtime/pulse/native", launch("pipewire-pulse"))
            # Synthetic virtual sources only, never ALSA or Bluetooth.
            for name in ["porta_private", "porta_other"]:
                command("pactl", "load-module", "module-null-sink", "sink_name=" + name,
                        "media.class=Audio/Source/Virtual", "channels=1", "rate=48000")
            sources = json.loads(command("pactl", "-f", "json", "list", "sources"))
            names = {source["name"] for source in sources}
            assert {"porta_private", "porta_other"} <= names <= {
                "porta_private", "porta_other", "auto_null.monitor"}, sources
            target, other = "porta_private", "porta_other"
            command("pactl", "set-default-source", other)
            # SDL's environment override differs from the default source. The
            # monitor must follow the recording stream instead of the default.
            env["PULSE_SOURCE"] = target
            if native_pipewire:
                # SDL PipeWire uses its server default rather than PULSE_SOURCE.
                command("pactl", "set-default-source", target)
            command("pactl", "set-source-mute", target, "1")
            events = queue.Queue()
            log = (scratch / "capture.log").open("w")
            logs.append(log)
            # SDL's optional desktop portal integration is irrelevant to audio
            # capture; prevent it from activating GUI/document services at all.
            capture_env = dict(env, DBUS_SESSION_BUS_ADDRESS="unix:path=" + str(root / "no-bus"))
            capture = subprocess.Popen([binary] + (["--native-pipewire"] if native_pipewire else []),
                                       env=capture_env, stdin=subprocess.PIPE,
                                       stdout=subprocess.PIPE, stderr=log, text=True, bufsize=1)
            processes.append(capture)

            def read_events():
                for line in capture.stdout:
                    log.write(line)
                    log.flush()
                    events.put(line.strip())

            reader = threading.Thread(target=read_events, daemon=True)
            reader.start()

            def expect(message):
                try:
                    actual = events.get(timeout=5)
                except queue.Empty:
                    (scratch / "routing.json").write_text(command("pactl", "-f", "json", "list", "source-outputs"))
                    (scratch / "sources.json").write_text(command("pactl", "-f", "json", "list", "sources"))
                    raise AssertionError(f"Missing {message}; capture status {capture.poll()}") from None
                assert actual == message, (message, actual)

            def quiet():
                try:
                    unexpected = events.get(timeout=0.5)
                except queue.Empty:
                    return
                raise AssertionError(f"Unexpected notification: {unexpected}")

            def send(message):
                capture.stdin.write(message + "\n")
                capture.stdin.flush()

            expect("ACTIVE")
            expect("MUTED")
            command("pactl", "set-source-mute", target, "0")
            expect("UNMUTED")
            command("pactl", "set-source-mute", target, "0")
            command("pactl", "set-source-mute", other, "1")
            quiet()  # Deduplicated; unrelated/default source must not warn.
            command("pactl", "set-source-mute", target, "1")
            expect("MUTED")
            # Move SDL's actual recording stream to another (unmuted) source.
            command("pactl", "set-source-mute", other, "0")
            outputs = json.loads(command("pactl", "-f", "json", "list", "source-outputs"))
            assert len(outputs) == 1, outputs
            command("pactl", "move-source-output", str(outputs[0]["index"]), other)
            expect("UNMUTED")
            command("pactl", "set-source-mute", other, "1")
            expect("MUTED")
            send("stop")
            expect("STOPPED")
            command("pactl", "set-source-mute", other, "0")
            command("pactl", "set-source-mute", other, "1")
            quiet()  # Porta's mic toggle stops the monitor and all warnings.
            send("start")
            expect("ACTIVE")
            expect("MUTED")
            send("quit")
            assert capture.wait(timeout=5) == 0
            reader.join(timeout=2)
            assert not json.loads(command("pactl", "-f", "json", "list", "source-outputs"))
            print(f"Private PipeWire/Pulse ({'native PipeWire' if native_pipewire else 'SDL Pulse'}): "
                  "startup mute, mute/unmute, deduplication, actual capture source, "
                  "source move, mic off/restart and teardown passed")
        finally:
            for process in reversed(processes):
                if process.poll() is None: process.terminate()
            for process in reversed(processes):
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            if reader is not None: reader.join(timeout=2)
            for log in logs: log.close()


if __name__ == "__main__":
    if len(sys.argv) == 2:
        binary = str(Path(sys.argv[1]).resolve(strict=True))
        subprocess.run(["dbus-run-session", "--", sys.executable, __file__, "--private-bus", binary], check=True)
        subprocess.run(["dbus-run-session", "--", sys.executable, __file__, "--private-bus", binary,
                        "--native-pipewire"], check=True)
    elif len(sys.argv) == 3 and sys.argv[1] == "--private-bus":
        smoke(sys.argv[2])
    elif len(sys.argv) == 4 and sys.argv[1] == "--private-bus" and sys.argv[3] == "--native-pipewire":
        smoke(sys.argv[2], native_pipewire=True)
    else:
        raise SystemExit(__doc__)
