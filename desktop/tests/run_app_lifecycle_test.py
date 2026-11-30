"""Build against an existing desktop build and run in a private network namespace.

Usage: python3 tests/run_app_lifecycle_test.py BUILD/app OUTPUT_DIRECTORY
All settings, helpers and ADB processes are isolated temporary test fixtures.
"""
from pathlib import Path
import os
import shlex
import signal
import subprocess
import sys
import tempfile

build, output = (Path(arg).resolve() for arg in sys.argv[1:])
output.mkdir(parents=True, exist_ok=True)
with tempfile.NamedTemporaryFile(mode="w", suffix=".mk") as makefile:
    makefile.write("porta-test-vars:\n")
    for key in ("CXX", "CXXFLAGS", "INCPATH", "DEFINES", "OBJECTS", "LIBS"):
        makefile.write(f"\t@echo '{key}=$({key})'\n")
    makefile.flush()
    raw = subprocess.check_output(
        ["make", "-s", "-f", "Makefile.Release", "-f", makefile.name, "porta-test-vars"],
        cwd=build, text=True,
    )
variables = dict(line.split("=", 1) for line in raw.splitlines())
flags = [flag for key in ("CXXFLAGS", "INCPATH", "DEFINES")
         for flag in shlex.split(variables[key]) if not flag.startswith("-DVERSION_STR=")]
binary = output / "app_lifecycle_test"
command = shlex.split(variables["CXX"]) + flags + [
    '-DVERSION_STR="lifecycle-test"', "-UNDEBUG", "-fno-access-control",
    str(Path(__file__).with_name("app_lifecycle_test.cpp").resolve()),
] + [obj for obj in shlex.split(variables["OBJECTS"]) if not obj.endswith("/main.o")]
command += shlex.split(variables["LIBS"]) + ["-o", str(binary)]
with (output / "lifecycle-build.log").open("w") as log:
    subprocess.run(command, cwd=build, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=180)
for mode in ("normal", "auxiliary", "phone-stream", "pc-stream"):
    with tempfile.TemporaryDirectory(prefix="porta-lifecycle-") as temporary, \
            (output / f"lifecycle-{mode}.log").open("w") as log:
        environment = os.environ.copy()
        environment["PORTA_LIFECYCLE_TEMP_ROOT"] = temporary
        process = subprocess.Popen(
            ["unshare", "-Urn", "bash", "-c", '/usr/sbin/ip link set lo up && exec "$@"',
             "bash", str(binary), mode], env=environment, stdout=log, stderr=subprocess.STDOUT, start_new_session=True,
        )
        try:
            result = process.wait(timeout=12)
        finally:
            # Only descendants of this test process; clean up on failure too.
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            process.wait(timeout=5)
        if result != 0:
            raise SystemExit(f"lifecycle {mode} failed: {result}; see {log.name}")
    print(f"lifecycle {mode}: passed", flush=True)
