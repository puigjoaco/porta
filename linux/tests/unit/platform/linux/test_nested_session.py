#!/usr/bin/python3
"""Prevent nested desktop fixtures from auto-starting unrelated KDE services."""
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[4]
spec = importlib.util.spec_from_file_location("nested_session", ROOT / "tests/integration/linux/nested_session.py")
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)


class PrivateDesktopSessionTest(unittest.TestCase):
    """Exercise the bus boundary before any Qt application can be started."""

    @unittest.skipUnless(shutil.which("dbus-run-session") and importlib.util.find_spec("dbus"), "requires private D-Bus tools")
    def test_unrelated_services_cannot_activate_and_core_limits_are_zero(self):
        with tempfile.TemporaryDirectory() as folder:
            command = fixture.private_bus_command(folder)
            env = os.environ.copy()
            for key in ("DBUS_SESSION_BUS_ADDRESS", "DBUS_STARTER_ADDRESS", "DBUS_STARTER_BUS_TYPE"):
                env.pop(key, None)
            code = '''import dbus, resource
bus=dbus.SessionBus()
assert set(bus.list_activatable_names()) == {"org.freedesktop.DBus"}
for name in ("org.freedesktop.portal.Desktop", "org.freedesktop.impl.portal.desktop.kde",
             "org.kde.kwalletd6", "org.kde.ksecretd", "org.kde.kded6", "org.kde.plasma-welcome"):
    try:
        bus.start_service_by_name(name)
    except dbus.DBusException as error:
        assert error.get_dbus_name() == "org.freedesktop.DBus.Error.ServiceUnknown", str(error)
    else:
        raise AssertionError(name + " unexpectedly activated")
assert resource.getrlimit(resource.RLIMIT_CORE) == (0, 0)
'''
            result = subprocess.run(command + [sys.executable, "-c", code], env=env, capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_startup_overrides_stay_in_private_config(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with patch.object(Path, "glob", return_value=[Path("/unused/fixture.desktop")]):
                fixture.private_bus_command(root)
            self.assertIn("Hidden=true", (root / "config/autostart/fixture.desktop").read_text())
            self.assertIn("autoUpdateDisabled=true", (root / "config/kconf_updaterc").read_text())
            self.assertIn("Enabled=false", (root / "config/kwalletrc").read_text())


if __name__ == "__main__":
    unittest.main()
