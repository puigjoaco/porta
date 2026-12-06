#!/usr/bin/env python3
"""Run camera_pipewire_test on synthetic video, never the desktop's PipeWire.

Usage: python3 tests/camera_pipewire_smoke.py /absolute/path/camera_pipewire_test
Requires PipeWire's videotestsrc SPA plugin, WirePlumber, dbus-run-session,
and /usr/bin/python3 with dbus-python and PyGObject. A private mocked camera
portal grants only a socket to the private server. The negotiated input is
asserted to be 1080p; the forwarded H264 remains 720p.
Logs stay under ~/.cache/porta/camera-pipewire-smoke/.
"""
import json
import os
import resource
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def smoke(binary):
    scratch = Path.home() / ".cache/porta/camera-pipewire-smoke"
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

        def command(*args, warning=None):
            result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=150 if "--recover-remote" in args else 50 if "--generic-backoff" in args else 15)
            if result.returncode:
                raise RuntimeError(f"{args[0]} failed ({result.returncode}): {result.stdout}{result.stderr}")
            if warning is not None:
                assert "Camera unavailable: " + warning in result.stderr, result.stderr
            with (scratch / "capture.log").open("a") as log:
                log.write(result.stdout + result.stderr)
            return result.stdout

        # Portal services activated by our private bus also use the private data
        # directory. Do not update the desktop bus or the systemd user manager.
        command("dbus-update-activation-environment", "XDG_RUNTIME_DIR", "XDG_CONFIG_HOME",
                "XDG_STATE_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME")

        mock = str(Path(__file__).with_name("camera_portal_mock.py"))
        portal_log = (scratch / "portal.log").open("w")
        portal = subprocess.Popen(["/usr/bin/python3", mock], env=env, stdout=portal_log, stderr=subprocess.STDOUT)
        try:
            for _ in range(50):
                if (root / "portal-ready").exists(): break
                if portal.poll() is not None: raise RuntimeError("Private mocked portal exited")
                time.sleep(0.1)
            else: raise RuntimeError("Private mocked portal not ready")
            run_modes(binary, root, scratch, env, command, mock)
        finally:
            portal.terminate()
            portal.wait(timeout=5)
            portal_log.close()


def run_modes(binary, root, scratch, env, command, mock):
    for with_camera in [True, False]:
        mode = "video" if with_camera else "empty"
        source = """
context.spa-libs = { videotestsrc = videotestsrc/libspa-videotestsrc }
context.objects = [
 { factory = spa-node-factory args = {
  factory.name = videotestsrc
  node.name = samsung_camera_test
  node.description = "Samsung Intel Camera"
  media.class = Video/Source
  media.role = Camera
  node.driver = true
  node.param.Props = { live = true patternType = 1 }
 } }
]
""" if with_camera else "context.spa-libs = { videotestsrc = videotestsrc/libspa-videotestsrc }\ncontext.objects = []\n"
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
                expected.add("samsung_camera_test")
            assert set(names) == expected, names
            print("Private nodes:", names, flush=True)
            command("/usr/bin/python3", mock, "--mode", "allow")
            if with_camera:
                # Exercise the real host gate and shared transport observation
                # against this private camera. The client waits at each release
                # checkpoint while we independently inspect producer consumers.
                with (scratch / "automatic-demand.log").open("w+") as capture_log:
                    capture = subprocess.Popen([binary, "--automatic-demand"], env=env,
                                               stdout=capture_log, stderr=subprocess.STDOUT)
                    processes.append(capture)
                    for checkpoint in range(7):
                        for _ in range(200):
                            capture_log.seek(0)
                            output = capture_log.read()
                            if f"RELEASED {checkpoint} " in output: break
                            if capture.poll() is not None: raise RuntimeError(output)
                            time.sleep(0.05)
                        else: raise RuntimeError(f"Automatic camera release {checkpoint} timed out: {output}")
                        if checkpoint == 0:
                            stats = json.loads(command("/usr/bin/python3", mock, "--stats"))
                            assert stats["authorized"] == 0, stats
                        time.sleep(1)  # WirePlumber's idle suspend delay.
                        snapshot = json.loads(command("pw-dump"))
                        source = next(node for node in snapshot if node.get("info", {}).get("props", {}).get("node.name") == "samsung_camera_test")
                        source_id = source["id"]
                        consumers = [link for link in snapshot if link.get("type") == "PipeWire:Interface:Link" and
                                     link.get("info", {}).get("output-node-id") == source_id]
                        streams = [node for node in snapshot if node.get("info", {}).get("props", {}).get("media.class") == "Stream/Input/Video"]
                        assert not consumers and not streams, (consumers, streams)
                        assert source["info"]["state"] in ("suspended", "idle"), source["info"]["state"]
                        print(f"Released {checkpoint}: zero consumers, zero capture streams, producer {source['info']['state']}; no frame dequeues possible", flush=True)
                        (root / f"release-ack-{checkpoint}").touch()
                    assert capture.wait(timeout=15) == 0
                    capture_log.seek(0)
                    print(capture_log.read(), end="", flush=True)
                with (scratch / "default-camera.log").open("w+") as capture_log:
                    capture = subprocess.Popen([binary, "--recover-default"], env=env,
                                               stdout=capture_log, stderr=subprocess.STDOUT)
                    processes.append(capture)
                    for _ in range(100):
                        capture_log.seek(0)
                        if "Recovery active 1" in capture_log.read(): break
                        if capture.poll() is not None: raise RuntimeError("Default camera capture exited early")
                        time.sleep(0.05)
                    else: raise RuntimeError("Default camera not active")
                    command("pw-cli", "create-node", "spa-node-factory", '{ factory.name = videotestsrc node.name = usb_camera_test node.description = "USB hotplug camera" media.class = Video/Source media.role = Camera node.driver = true object.linger = true node.param.Props = { live = true patternType = 2 } }')
                    command("pw-metadata", "-n", "default", "0", "default.video.source", '{"name":"usb_camera_test"}', "Spa:String:JSON")
                    status = capture.wait(timeout=10)
                    capture_log.seek(0)
                    output = capture_log.read()
                    assert status == 0 and "Recovery active 2" in output, output
                    command("pw-metadata", "-n", "default", "0", "default.video.source", '{"name":"samsung_camera_test"}', "Spa:String:JSON")
                    # Leave the idle synthetic USB source until private-server
                    # teardown: affected videotestsrc versions abort on destroy.
                    # The explicit default above keeps subsequent tests on Samsung.
                    print("Private camera: newly plugged default picked up during the same session", flush=True)
                print(command(binary), end="", flush=True)
                print(command(binary, "--interrupt-loop"), end="", flush=True)
                print(command(binary, "--fail-send", warning="camera transport send failed"), end="", flush=True)
                print(command(binary, "--capture-retry"), end="", flush=True)
                print(command(binary, "--worker-fail-send"), end="", flush=True)
                for mode, argument in [("deny", "--deny"), ("dismiss", "--portal-failed"), ("remote-error", "--remote-error"), ("remote-denied", "--deny"), ("cancel", "--cancel-portal"), ("revoke", "--revoke")]:
                    command("/usr/bin/python3", mock, "--mode", mode)
                    warning = {"deny": "portal permission was denied or dismissed",
                               "dismiss": "portal permission request was cancelled or failed",
                               "remote-error": "portal PipeWire remote could not be opened",
                               "remote-denied": "portal PipeWire remote could not be opened",
                               "revoke": "PipeWire connection failed or access was revoked"}.get(mode)
                    print(command(binary, argument, warning=warning), end="", flush=True)
                    stats = json.loads(command("/usr/bin/python3", mock, "--stats"))
                    assert stats["opened"] == (1 if mode == "revoke" else 0), stats
                    if mode == "cancel": assert stats["closed"] == 1, stats
                # Lose an established socket, then fail OpenPipeWireRemote twice
                # before the private server is usable again. Each attempt must
                # reauthorize; no denial/failed-open may silently bypass it.
                command("/usr/bin/python3", mock, "--mode", "reopen-error")
                print(command(binary, "--recover-remote"), end="", flush=True)
                stats = json.loads(command("/usr/bin/python3", mock, "--stats"))
                assert stats == {"opened": 2, "closed": 0, "authorized": 4, "remote_calls": 4}, stats
                print("Private portal: socket loss + two failed remote reopens recover after four fresh authorizations", flush=True)
                command("/usr/bin/python3", mock, "--mode", "allow")
                print(command(binary, "--device-missing", warning="no matching camera became available through the portal before timeout"), end="", flush=True)
                nodes = json.loads(command("pw-dump"))
                assert not any(node.get("info", {}).get("props", {}).get("media.class") == "Stream/Input/Video"
                               for node in nodes), "Capture stream leaked after stop"
                print("Capture nodes removed after stop and send failure", flush=True)
                # Hide the synthetic source from this private client's registry
                # while forwarding. Registry removal must terminate capture promptly.
                source_id = next(node["id"] for node in nodes
                                 if node.get("info", {}).get("props", {}).get("node.name") == "samsung_camera_test")
                with (scratch / "unplug.log").open("w+") as capture_log:
                    capture = subprocess.Popen([binary, "--unplug"], env=env, stdout=capture_log, stderr=subprocess.STDOUT)
                    processes.append(capture)
                    for _ in range(50):
                        capture_log.seek(0)
                        if "Negotiated 1920x1080" in capture_log.read(): break
                        if capture.poll() is not None: raise RuntimeError("Capture exited before synthetic unplug")
                        time.sleep(0.1)
                    else: raise RuntimeError("Capture not ready for synthetic unplug")
                    snapshot = json.loads(command("pw-dump"))
                    client_id = next(node["id"] for node in snapshot
                                     if node.get("type") == "PipeWire:Interface:Client" and
                                     str(node.get("info", {}).get("props", {}).get("application.process.id")) == str(capture.pid))
                    # Remove the source from this client's registry by revoking
                    # its private-node read permission. This delivers the same
                    # global_remove as unplug, without videotestsrc's faulty clear.
                    command("pw-cli", "permissions", str(client_id), str(source_id), "0")
                    assert capture.wait(timeout=5) == 0
                    capture_log.seek(0)
                    print(capture_log.read(), end="", flush=True)
            else:
                command("/usr/bin/python3", mock, "--mode", "allow")
                print(command(binary, "--generic-backoff"), end="", flush=True)
                stats = json.loads(command("/usr/bin/python3", mock, "--stats"))
                assert stats["authorized"] == 2, stats
                command("/usr/bin/python3", mock, "--mode", "allow")
                print(command(binary, "--empty", warning="no matching camera became available through the portal before timeout"), end="", flush=True)
                print(command(binary, "--cancel-enumeration"), end="", flush=True)
                print(command(binary, "--retry-stop"), end="", flush=True)
                # Portal permissions can expose the camera after the client's
                # core syncs completed. Publish a node only after it is waiting.
                with (scratch / "delayed-camera.log").open("w+") as capture_log:
                    capture = subprocess.Popen([binary, "--recover-device"], env=env, stdout=capture_log, stderr=subprocess.STDOUT)
                    processes.append(capture)
                    time.sleep(6)
                    assert capture.poll() is None, "Camera worker gave up instead of retrying unavailable device"
                    command("pw-cli", "create-node", "spa-node-factory", '{ factory.name = videotestsrc node.name = samsung_camera_test node.description = "Samsung Intel Camera" media.class = Video/Source media.role = Camera node.driver = true object.linger = true node.param.Props = { live = true patternType = 1 } }')
                    status = capture.wait(timeout=10)
                    capture_log.seek(0)
                    output = capture_log.read()
                    assert status == 0, output
                    print(output, end="", flush=True)
                    assert "Cámara apagada" in output, output
                    assert "automatic capture recovery" in output, output
                    print("Private portal: camera worker recovers after device becomes available, same session", flush=True)
        finally:
            for process in reversed(processes):
                if process.poll() is None:
                    if process.args[0] == "pipewire":
                        # SPA videotestsrc may abort in clear(); this server owns
                        # only disposable synthetic nodes, so bypass that teardown.
                        process.kill()
                    else:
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
    # videotestsrc can abort during private-server teardown on some SPA versions.
    # Never create desktop crash reports or dumps for a disposable fake source.
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    if len(sys.argv) == 2:
        # A private D-Bus keeps WirePlumber away from the desktop's portal services.
        binary = str(Path(sys.argv[1]).resolve(strict=True))
        subprocess.run(["dbus-run-session", "--", sys.executable, __file__, "--private-bus", binary], check=True)
    elif len(sys.argv) == 3 and sys.argv[1] == "--private-bus":
        smoke(sys.argv[2])
    else:
        raise SystemExit(__doc__)
