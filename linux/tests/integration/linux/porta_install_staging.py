#!/usr/bin/python3
"""Check Linux apps.json packaging without installing onto the real system.

Usage: python3 tests/integration/linux/porta_install_staging.py BUILD_DIR ARTIFACT_DIR
Works with either Porta or upstream builds. Retains the install log and selected
JSON, and removes the temporary DESTDIR, including staged binaries, on exit.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]


def check(build, artifacts):
    """Stage real CMake install rules and reject wrong or duplicate app assets."""
    cache = dict(line.split("=", 1) for line in (build / "CMakeCache.txt").read_text().splitlines()
                 if "=" in line and not line.startswith(("#", "//")))
    porta = cache.get("SUNSHINE_BUILD_PORTA:BOOL") == "ON"
    source = ROOT / ("src_assets/linux/porta/apps.json" if porta else "src_assets/linux/assets/apps.json")
    expected = json.loads(source.read_text())
    artifacts.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="install-", dir=artifacts) as directory:
        stage = Path(directory)
        env = dict(os.environ, DESTDIR=str(stage))
        with (artifacts / "install.log").open("w") as log:
            # Use the normal component's separate manifest: a previous sudo
            # install may have left the aggregate install_manifest.txt root-owned.
            subprocess.run(["cmake", "--install", str(build), "--component", "Unspecified"], env=env, stdout=log,
                           stderr=subprocess.STDOUT, check=True, timeout=120)
        candidates = list(stage.rglob("apps.json"))
        assert len(candidates) == 1, "expected exactly one installed apps.json"
        installed = candidates[0]
        actual = json.loads(installed.read_text())
        assert actual == expected, "installed apps.json differs from selected platform source"
        assert json.loads((build / "assets/apps.json").read_text()) == expected, "wrong build-tree seed"
        # Duplicate rules can silently skip the second source based on timestamps.
        target = "/" + str(installed.relative_to(stage))
        manifest = (build / "install_manifest_Unspecified.txt").read_text().splitlines()
        assert manifest.count(target) == 1, "apps.json installed by competing rules"
        (artifacts / "installed-apps.json").write_text(installed.read_text())
        print("PASS: " + target + " apps=" + repr([app["name"] for app in actual["apps"]]))


if __name__ == "__main__":
    check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
