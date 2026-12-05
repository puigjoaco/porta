#!/usr/bin/python3
"""Verify phone microphone recording without changing the desktop's audio graph.

Usage: heavy python3 tests/integration/linux/porta_microphone_isolated.py ARTIFACT_DIR
Requires a microphone-enabled test build. Private null sinks stand in for local
inputs; check switching, restoration, explicit selection and disabled switching.
"""
import os
import json
import re
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[3]
BUILD = Path(os.environ.get("SUNSHINE_TEST_BUILD_DIR", ROOT / "cmake-build-kwin"))


def outer(destination):
    """Give PipeWire/Pulse and the test a private runtime, bus, config and state."""
    destination.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="porta-audio-") as directory:
        root = Path(directory)
        env = os.environ.copy()
        for key in ("DISPLAY", "WAYLAND_DISPLAY", "SESSION_MANAGER", "DBUS_SESSION_BUS_ADDRESS",
                    "DBUS_STARTER_ADDRESS", "DBUS_STARTER_BUS_TYPE", "PIPEWIRE_REMOTE",
                    "PIPEWIRE_RUNTIME_DIR", "PULSE_RUNTIME_PATH", "PORTA_HOST_STATUS_FILE"):
            env.pop(key, None)
        for name in ("RUNTIME", "CONFIG", "DATA", "STATE", "CACHE"):
            path = root / name.lower()
            path.mkdir(mode=0o700)
            env[f"XDG_{name}_DIR" if name == "RUNTIME" else f"XDG_{name}_HOME"] = str(path)
        env.update(PULSE_SERVER="unix:" + str(root / "runtime/pulse/native"),
                   GCOV_PREFIX=str(root / "gcov"), SUNSHINE_TEST_MICROPHONE_INTEGRATION="1")
        process = subprocess.Popen(["dbus-run-session", "--", sys.executable, str(Path(__file__).resolve()),
                                    "--inner", str(destination)], cwd=root, env=env, start_new_session=True)
        print(f"PORTA_AUDIO_SESSION pid={process.pid} cwd={root}", flush=True)
        try:
            return process.wait(timeout=90)
        finally:
            try:
                os.killpg(process.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass


def inner(destination):
    """Exercise the real guardian against private PipeWire/Pulse servers only."""
    runtime = Path(os.environ["XDG_RUNTIME_DIR"])
    assert runtime.parent.name.startswith("porta-audio-")
    children, logs = [], []
    recording_failures = []

    def start(name, args):
        """Record owned pids and retain long diagnostic output in the artifact directory."""
        log = (destination / (name + ".log")).open("w")
        logs.append(log)
        process = subprocess.Popen(args, stdout=log, stderr=log)
        children.append(process)
        print(f"PORTA_AUDIO_PROCESS name={name} pid={process.pid}", flush=True)
        return process

    def pulse(*args):
        """Address only the private Pulse socket, even if the parent has a live server."""
        return subprocess.run(["pactl", "--server=" + os.environ["PULSE_SERVER"], *args],
                              check=True, capture_output=True, text=True, timeout=3).stdout.strip()

    try:
        start("pipewire", ["pipewire"])
        start("wireplumber", ["wireplumber", "--profile", "policy"])
        start("pulse", ["pipewire-pulse"])
        deadline = time.monotonic() + 10
        while not (runtime / "pulse/native").is_socket():
            assert time.monotonic() < deadline, "private Pulse startup timed out"
            time.sleep(.05)
        pulse("load-module", "module-null-sink", "sink_name=porta_fixture")
        pulse("load-module", "module-null-sink", "sink_name=porta_user_choice")
        pulse("set-default-sink", "porta_fixture")
        topology = start("audio-topology", [str(BUILD / "tests/test_sunshine"),
                                            "--gtest_filter=Porta*:Microphone.*:Camera.*:*AudioTest*"])
        assert topology.wait(timeout=20) == 0, "Porta device topology/layout/capture test failed"
        assert pulse("get-default-sink") == "porta_fixture", "previous default sink was not restored"
        if os.environ.get("SUNSHINE_TEST_AUDIO_TOPOLOGY_ONLY") == "1":
            return 0
        pulse("set-default-source", "porta_fixture.monitor")
        demand = start("microphone-demand", [str(BUILD / "tests/test_sunshine"),
                                             "--gtest_filter=MicrophoneIntegration.DemandFollowsARecordingApp"])
        assert demand.wait(timeout=30) == 0, "microphone capture demand test failed"
        assert pulse("get-default-source") == "porta_fixture.monitor", "demand test changed the default input"
        print("PASS: microphone capture demand follows a recording app", flush=True)
        if os.environ.get("SUNSHINE_TEST_MICROPHONE_DEMAND_ONLY") == "1":
            return 0
        for version in (1, 2):
            for mode in ("normal", "disabled", "crash", "user-choice"):
                pulse("set-default-source", "porta_fixture.monitor")
                expected = pulse("get-default-source")
                name = "SyntheticOpusWithSwitchingDisabled" if mode == "disabled" else "SyntheticOpusBecomesARecordableSine"
                if version == 2:
                    name = name.replace("SyntheticOpus", "SyntheticOpusV2")
                test = start(f"microphone-v{version}-" + mode, [str(BUILD / "tests/test_sunshine"),
                                                    "--gtest_filter=PortaDefaults.*:MicrophoneIntegration." + name])
                observed_virtual_source, switched = False, False
                graph_snapshot = False
                deadline = time.monotonic() + 15
                while test.poll() is None:
                    current = pulse("get-default-source")
                    observed_virtual_source |= "porta_microphone" in pulse("list", "sources", "short")
                    switched |= current == "porta_microphone"
                    if mode == "normal" and observed_virtual_source and not graph_snapshot:
                        graph_snapshot = True
                        start(f"graph-v{version}", ["pw-top", "-b", "-n", "3"])
                        dump = subprocess.run(["pw-dump"], capture_output=True, text=True, timeout=3)
                        (destination / f"graph-v{version}.json").write_text(dump.stdout)
                    if mode == "disabled":
                        assert current == expected, "disabled policy changed the default input"
                    if switched and mode in ("crash", "user-choice"):
                        if mode == "user-choice":
                            expected = "porta_user_choice.monitor"
                            pulse("set-default-source", expected)
                        test.kill()  # Only this task's host/test process; guardian must handle EOF.
                        test.wait(timeout=5)
                        break
                    assert time.monotonic() < deadline, "native microphone test timed out"
                    time.sleep(.02)
                if mode in ("normal", "disabled"):
                    if test.returncode != 0:
                        recording_failures.append(f"v{version} {mode}: native recording/continuity/latency test failed")
                else:
                    assert test.returncode == -signal.SIGKILL, "host was not killed during live audio"
                assert observed_virtual_source, "no native phone source was observed"
                assert switched == (mode != "disabled"), "unexpected default-source switching policy"
                # The guardian is independent of the killed host and restores asynchronously.
                deadline = time.monotonic() + 5
                while pulse("get-default-source") != expected:
                    assert time.monotonic() < deadline, "previous default was not restored"
                    time.sleep(.02)
                print(f"PASS: microphone v{version} " + mode + " default-source lifecycle", flush=True)
        results = {}
        for version in (1, 2):
            values = []
            for mode in ("normal", "disabled"):
                log = (destination / f"microphone-v{version}-{mode}.log").read_text()
                match = re.search(r"latency_ms=([0-9.]+)", log)
                assert match, "missing packet-to-record measurement"
                values.append(float(match.group(1)))
            results[f"v{version}"] = {"latency_ms": values, "mean_latency_ms": sum(values) / len(values)}
        assert max(results["v2"]["latency_ms"]) < 50, "v2 exceeds latency target"
        assert results["v2"]["mean_latency_ms"] < results["v1"]["mean_latency_ms"], "v2 did not improve latency"
        (destination / "latency.json").write_text(json.dumps(results, indent=2) + "\n")
        print(json.dumps(results), flush=True)
        assert not recording_failures, "; ".join(recording_failures)
        return 0
    finally:
        for process in reversed(children):
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=3)
            print(f"PORTA_AUDIO_STOPPED pid={process.pid} status={process.returncode}", flush=True)
        for log in logs:
            log.close()


if __name__ == "__main__":
    sys.exit(inner(Path(sys.argv[2])) if sys.argv[1] == "--inner" else outer(Path(sys.argv[1]).resolve()))
