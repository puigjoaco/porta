#!/usr/bin/python3
"""Porta session, migration and privileged-boundary tests; no live service changes."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import socket
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[4]


def module(name):
    """Load the source module without requiring installation or root access."""
    spec = importlib.util.spec_from_file_location(name, ROOT / "src_assets/linux/porta" / (name + ".py"))
    value = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(value)
    return value


host = module("porta_host")
ctl = module("porta_hostctl")


class ServiceTemplateTest(unittest.TestCase):
    """The host can raise thread priority only within its bounded normal scheduling range."""

    def test_nice_limit_is_bounded_without_default_boost_or_realtime(self):
        template = (ROOT / "src_assets/linux/porta/porta-host@.service.in").read_text()
        settings = dict(line.split("=", 1) for line in template.splitlines()
                        if "=" in line and not line.startswith("#"))
        self.assertEqual(settings["LimitNICE"], "-15")  # RLIMIT_NICE = 20 - (-15) = 35
        self.assertEqual(settings["LimitRTPRIO"], "0")
        self.assertNotIn("Nice", settings)
        self.assertNotIn("AmbientCapabilities", settings)
        self.assertNotIn("CPUSchedulingPolicy", settings)


class MigrationTest(unittest.TestCase):
    """Adoption retains identity, uses the intended config and never destroys legacy state."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.home = Path(self.temp.name)
        self.root = self.home / ".config"
        self.legacy = self.root / "sunshine"
        self.legacy.mkdir(parents=True)

    def adopt(self):
        """Run the real copying code in the private filesystem fixture."""
        return host.migrate(self.home)

    def old_host(self):
        """Emulate a host published by a build before the microphone migration."""
        destination, _ = self.adopt()
        (destination / ".microphone-default-v1.json").unlink()
        return destination

    def test_preserves_only_owner_execute_permission_on_copied_helpers(self):
        helpers = self.legacy / "helpers"
        helpers.mkdir(mode=0o755)
        for name, mode in (("prep.sh", 0o755), ("data", 0o644), ("group-only.sh", 0o650)):
            (helpers / name).write_text("fixture")
            (helpers / name).chmod(mode)
        destination, _ = self.adopt()
        self.assertEqual((destination / "helpers").stat().st_mode & 0o777, 0o700)
        for name, expected in (("prep.sh", 0o700), ("data", 0o600), ("group-only.sh", 0o600)):
            self.assertEqual((destination / "helpers" / name).stat().st_mode & 0o777, expected)
        self.assertEqual((helpers / "prep.sh").stat().st_mode & 0o777, 0o755)

    def test_interactive_migration_matches_service_root_despite_inherited_xdg(self):
        account = SimpleNamespace(pw_uid=os.getuid(), pw_name="fixture", pw_dir=str(self.home))
        (self.legacy / "sunshine.conf").write_text("capture = kwin\n")
        with patch.dict(host.os.environ, {"XDG_CONFIG_HOME": str(self.home / "other"), "HOME": "/wrong"}), \
                patch.object(host.pwd, "getpwuid", return_value=account), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(host.main(["migrate"]), 0)
            self.assertEqual(host.base_environment(account)["XDG_CONFIG_HOME"], str(self.root))
        self.assertIn("capture = kwin", (self.root / "porta/host/host.conf").read_text())
        self.assertFalse((self.home / "other").exists())

    def test_preserves_pairings_credentials_and_relative_paths(self):
        state = {"root": {"uniqueid": "fixture-identity", "named_devices": [
            {"name": "fixture-phone", "cert": "fixture-cert"},
            {"name": "fixture-laptop", "cert": "fixture-other-cert"}]},
                 "username": "fixture-admin", "password": "fixture-password-hash"}
        (self.legacy / "sunshine_state.json").write_text(json.dumps(state))
        (self.legacy / "credentials").mkdir()
        (self.legacy / "credentials/cakey.pem").write_text("fixture-key")
        (self.legacy / "sunshine.conf").write_text("capture = x11\n")
        (self.legacy / "sunshine-virtual.conf").write_text("capture = kwin\nfile_state = sunshine_state.json\n")
        before = {str(p.relative_to(self.legacy)): p.read_bytes() for p in self.legacy.rglob("*") if p.is_file()}
        destination, result = self.adopt()
        self.assertEqual(result, "copied")
        self.assertEqual(json.loads((destination / "host-state.json").read_text()), state)
        self.assertEqual((destination / "credentials/cakey.pem").read_text(), "fixture-key")
        self.assertIn("capture = kwin", (destination / "host.conf").read_text())
        self.assertEqual(before, {str(p.relative_to(self.legacy)): p.read_bytes() for p in self.legacy.rglob("*") if p.is_file()})
        self.assertEqual((destination / "credentials/cakey.pem").stat().st_mode & 0o777, 0o600)

    def test_idempotent_and_never_overwrites_existing_destination(self):
        destination, _ = self.adopt()
        (destination / "host.conf").write_text("keep this exact value")
        (self.legacy / "sunshine.conf").write_text("replacement")
        self.assertEqual(self.adopt(), (destination, "existing"))
        self.assertEqual((destination / "host.conf").read_text(), "keep this exact value")

    def test_existing_empty_destination_is_authoritative(self):
        destination = self.root / "porta/host"
        destination.mkdir(parents=True)
        self.assertEqual(self.adopt(), (destination, "existing"))
        self.assertEqual(list(destination.iterdir()), [])

    def test_rebases_only_known_legacy_absolute_paths(self):
        (self.legacy / "sunshine.conf").write_text(
            f"file_state = {self.legacy}/state.json\n"
            f"pkey = {self.legacy}/credentials/key\n"
            "cert = /external/cert.pem\n"
            f"prep_cmd = {self.legacy}/tool\n")
        destination, _ = self.adopt()
        text = (destination / "host.conf").read_text()
        self.assertIn(f"file_state = {destination}/state.json", text)
        self.assertIn(f"pkey = {destination}/credentials/key", text)
        self.assertIn("cert = /external/cert.pem", text)
        self.assertIn(f"prep_cmd = {self.legacy}/tool", text)

    def test_symlinks_are_copied_without_writing_back_to_legacy(self):
        (self.legacy / "actual.json").write_text("original")
        (self.legacy / "sunshine_state.json").symlink_to("actual.json")
        destination, _ = self.adopt()
        (destination / "host-state.json").write_text("new pairing")
        self.assertFalse((destination / "host-state.json").is_symlink())
        self.assertEqual((self.legacy / "actual.json").read_text(), "original")

    def test_escaping_relative_paths_preserve_original_external_targets(self):
        target = self.root / "porta/host"
        for key in host.PATH_KEYS:
            for relative in ("../shared/key.pem", "keys/../../shared/key.pem"):
                value = f"{key} = {relative} # preserve external credentials\n"
                updated = host.rebase_config(value, self.legacy, target)
                expected = os.path.abspath(self.legacy / relative)
                self.assertEqual(updated, f"{key} = {expected}# preserve external credentials\n")

    def test_escaping_absolute_path_remains_external(self):
        value = f"file_state = {self.legacy}/../outside-state.json\n"
        target = self.root / "porta/host"
        self.assertEqual(host.rebase_config(value, self.legacy, target), value)

    def test_failed_copy_never_publishes_partial_state(self):
        with patch.object(host.shutil, "copytree", side_effect=OSError("fixture failure")):
            with self.assertRaises(OSError):
                self.adopt()
        self.assertFalse((self.root / "porta/host").exists())
        self.assertEqual(list((self.root / "porta").glob(".host-migration-*")), [])

    def test_failed_data_sync_never_publishes_partial_state(self):
        (self.legacy / "sunshine_state.json").write_text("fixture original")
        with patch.object(host, "sync_tree", side_effect=OSError("fixture sync failure")):
            with self.assertRaises(OSError):
                self.adopt()
        self.assertFalse((self.root / "porta/host").exists())
        self.assertEqual((self.legacy / "sunshine_state.json").read_text(), "fixture original")

    def test_fresh_defaults_leave_microphone_policy_to_the_host(self):
        self.legacy.rmdir()
        destination, result = self.adopt()
        self.assertEqual(result, "fresh")
        text = (destination / "host.conf").read_text()
        # Automatic discovery contacts the interactive ScreenCast portal even
        # when KMS is available. Unattended startup must select KMS explicitly.
        self.assertIn("capture = kms\n", text)
        self.assertIn("origin_web_ui_allowed = pc", text)
        self.assertIn("system_tray = disabled", text)
        self.assertNotIn("microphone_switch_default", text)
        self.assertFalse((destination / "apps.json").exists())  # Seeded by the host from installed assets.

    def test_microphone_upgrade_removes_only_exact_seed_once(self):
        destination = self.old_host()
        config = destination / "host.conf"
        retained = (b"# microphone_switch_default = disabled\n"
                    b"microphone_switch_default=disabled\n"
                    b"microphone_switch_default = disabled # user choice\n"
                    b"microphone_switch_default = enabled\n"
                    b"other = keep\r\n")
        config.write_bytes(b"microphone_switch_default = disabled\n" + retained)
        host.migrate_microphone_default(destination)
        self.assertEqual(config.read_bytes(), retained)
        self.assertEqual(config.stat().st_mode & 0o777, 0o600)
        explicit = b"microphone_switch_default = disabled\n" + retained
        config.write_bytes(explicit)
        host.migrate_microphone_default(destination)
        self.assertEqual(config.read_bytes(), explicit)

    def test_microphone_upgrade_marks_even_configs_without_old_seed(self):
        destination = self.old_host()
        host.migrate_microphone_default(destination)
        config = destination / "host.conf"
        config.write_text("microphone_switch_default = disabled\n")
        host.migrate_microphone_default(destination)
        self.assertEqual(config.read_text(), "microphone_switch_default = disabled\n")

    def test_microphone_upgrade_retries_after_interrupted_marker_write(self):
        destination = self.old_host()
        config = destination / "host.conf"
        config.write_text("microphone_switch_default = disabled\nother = keep\n")
        with patch.object(host, "output_json", side_effect=OSError("fixture interruption")):
            with self.assertRaises(OSError):
                host.migrate_microphone_default(destination)
        self.assertEqual(config.read_text(), "other = keep\n")
        host.migrate_microphone_default(destination)
        config.write_text("microphone_switch_default = disabled\n")
        host.migrate_microphone_default(destination)
        self.assertEqual(config.read_text(), "microphone_switch_default = disabled\n")

    def test_microphone_upgrade_failed_replace_keeps_config_and_no_marker(self):
        destination = self.old_host()
        config = destination / "host.conf"
        original = b"microphone_switch_default = disabled\n"
        config.write_bytes(original)
        with patch.object(host.os, "replace", side_effect=OSError("fixture interruption")):
            with self.assertRaises(OSError):
                host.migrate_microphone_default(destination)
        self.assertEqual(config.read_bytes(), original)
        self.assertFalse((destination / ".microphone-default-v1.json").exists())
        self.assertEqual(list(destination.glob(".host.conf-*")), [])

    def test_launcher_runs_upgrade_and_preserves_existing_apps(self):
        destination = self.old_host()
        (destination / "host.conf").write_text("microphone_switch_default = disabled\n")
        apps = destination / "apps.json"
        apps.write_text('{"apps": [{"name": "My app"}]}')
        account = SimpleNamespace(pw_uid=os.getuid(), pw_name="fixture", pw_dir=str(self.home))
        with patch.object(host.pwd, "getpwuid", return_value=account), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(host.main(["migrate"]), 0)
        self.assertEqual((destination / "host.conf").read_text(), "")
        self.assertEqual(apps.read_text(), '{"apps": [{"name": "My app"}]}')

    def test_launcher_retains_upstream_opt_out_on_first_adoption(self):
        (self.legacy / "sunshine.conf").write_text("microphone_switch_default = disabled\n")
        account = SimpleNamespace(pw_uid=os.getuid(), pw_name="fixture", pw_dir=str(self.home))
        with patch.object(host.pwd, "getpwuid", return_value=account), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(host.main(["migrate"]), 0)
            self.assertEqual(host.main(["migrate"]), 0)
        self.assertEqual((self.root / "porta/host/host.conf").read_text(), "microphone_switch_default = disabled\n")


    def test_empty_path_defaults_and_opaque_custom_files_are_preserved(self):
        destination = self.root / "porta/host"
        destination.mkdir(parents=True)
        (destination / "sunshine.conf").write_text("file_state = \ncert = credentials/key.conf\n")
        (destination / "credentials").mkdir()
        opaque = b"\xff\x00opaque pinned key"
        (destination / "credentials/key.conf").write_bytes(opaque)
        (destination / "custom.conf").write_bytes(opaque)
        self.adopt()
        self.assertIn("file_state = \n", (destination / "host.conf").read_text())
        self.assertEqual((destination / "credentials/key.conf").read_bytes(), opaque)
        self.assertEqual((destination / "custom.conf").read_bytes(), opaque)

    def test_existing_porta_tree_renames_files_and_rebases_without_changing_identity(self):
        destination = self.root / "porta/host"
        destination.mkdir(parents=True)
        key = b"opaque existing private key"
        cert = b"opaque pinned certificate"
        (destination / "credentials").mkdir()
        (destination / "credentials/key.pem").write_bytes(key)
        (destination / "credentials/cert.pem").write_bytes(cert)
        state = b'{"root":{"uniqueid":"keep-paired-identity"}}'
        (destination / "sunshine_state.json").write_bytes(state)
        (destination / "sunshine-virtual.conf").write_text("capture = kwin\n")
        (destination / "sunshine-virtual.conf.bak-twopass").write_text("old backup\n")
        (destination / "host.conf").write_text(
            f"file_state = {destination}/sunshine_state.json\n"
            "credentials_file = sunshine_state.json\nlog_path = sunshine.log\n"
            "cert = credentials/cert.pem\npkey = credentials/key.pem\n")
        for suffix in ("", ".1", ".5"):
            (destination / ("sunshine.log" + suffix)).write_bytes(b"historical journal")
        self.assertEqual(self.adopt(), (destination, "existing"))
        self.assertEqual((destination / "host-state.json").read_bytes(), state)
        self.assertEqual((destination / "credentials/key.pem").read_bytes(), key)
        self.assertEqual((destination / "credentials/cert.pem").read_bytes(), cert)
        config = (destination / "host.conf").read_text()
        self.assertIn(f"file_state = {destination}/host-state.json", config)
        self.assertIn("credentials_file = host-state.json", config)
        self.assertIn("log_path = host.log", config)
        self.assertEqual((destination / "sunshine-virtual.conf.bak-twopass").read_text(), "old backup\n")
        self.assertFalse((destination / "sunshine-virtual.conf").exists())
        self.assertEqual((destination / "host.log.5").read_bytes(), b"historical journal")
        before = {p.relative_to(destination): p.read_bytes() for p in destination.rglob("*") if p.is_file()}
        self.adopt()
        self.assertEqual(before, {p.relative_to(destination): p.read_bytes() for p in destination.rglob("*") if p.is_file()})

    def test_conflicting_state_and_logs_survive_and_config_uses_renamed_state(self):
        destination = self.root / "porta/host"
        destination.mkdir(parents=True)
        for name, value in (("host-state.json", "new"), ("sunshine_state.json", "old"),
                            ("host.log", "new log"), ("sunshine.log", "old log")):
            (destination / name).write_text(value)
        (destination / "host.conf").write_text("file_state = sunshine_state.json\n")
        self.adopt()
        self.assertEqual((destination / "host-state.json").read_text(), "new")
        self.assertEqual((destination / "host-state.json.legacy-1").read_text(), "old")
        self.assertIn("file_state = host-state.json.legacy-1", (destination / "host.conf").read_text())
        self.assertEqual((destination / "host.log.legacy-1").read_text(), "old log")

    def test_existing_upgrade_failure_never_changes_original_tree(self):
        destination = self.root / "porta/host"
        destination.mkdir(parents=True)
        (destination / "sunshine.conf").write_text("capture = kwin\n")
        for operation in ("sync_tree", "exchange_directories"):
            with patch.object(host, operation, side_effect=OSError("interrupted fixture")):
                with self.assertRaises(OSError):
                    self.adopt()
            self.assertEqual((destination / "sunshine.conf").read_text(), "capture = kwin\n")
            self.assertFalse((destination / ".branding-v1.json").exists())
            self.assertFalse((destination / "host.conf").exists())

    def test_state_collision_preserves_active_pairings_and_default_credentials(self):
        # A tuple writes several assignments in order (an empty one first).
        for setting in (None, "", "sunshine_state.json", "host-state.json", "custom.json", ("", "custom.json")):
            with self.subTest(file_state=setting), tempfile.TemporaryDirectory() as directory:
                home = Path(directory)
                destination = home / ".config/porta/host"
                destination.mkdir(parents=True)
                states = {"sunshine_state.json": "previously-active",
                          "host-state.json": "other-state", "custom.json": "custom-state"}
                for name, identity in states.items():
                    (destination / name).write_text(json.dumps({
                        "root": {"uniqueid": identity, "named_devices": [{"name": "paired-client"}]},
                        "username": identity, "password": "fixture-hash"}))
                text = "# file_state = ignored.json\ncapture = kms\n"
                for value in (setting if isinstance(setting, tuple) else () if setting is None else (setting,)):
                    text += f"file_state = {value}\n"
                text += "min_log_level = 1\n"
                (destination / "host.conf").write_text(text)
                host.migrate(home)
                config = (destination / "host.conf").read_text()
                # Runtime uses the first non-comment assignment; credentials
                # follow file_state when credentials_file is not configured.
                selected = next(line.split("=", 1)[1].strip() for line in config.splitlines()
                                if line.startswith("file_state =") and line.split("=", 1)[1].strip())
                effective = next((v for v in (setting if isinstance(setting, tuple) else (setting,)) if v), None)
                expected = effective if effective in ("host-state.json", "custom.json") else "sunshine_state.json"
                self.assertEqual((destination / selected).read_text(), json.dumps({
                    "root": {"uniqueid": states[expected], "named_devices": [{"name": "paired-client"}]},
                    "username": states[expected], "password": "fixture-hash"}))
                before = config
                host.migrate(home)
                self.assertEqual((destination / "host.conf").read_text(), before)

    def test_state_collision_without_a_config_pins_the_legacy_default(self):
        for name in ("sunshine_state.json", "host-state.json"):
            (self.legacy / name).write_text(name)
        destination, _ = self.adopt()
        self.assertIn("file_state = host-state.json.legacy-1\n", (destination / "host.conf").read_text())
        self.assertEqual((destination / "host-state.json.legacy-1").read_text(), "sunshine_state.json")

    def test_only_exact_host_files_and_numbered_logs_are_renamed(self):
        destination = self.root / "porta/host"
        destination.mkdir(parents=True)
        for name in ("sunshine.conf.d", "sunshine-virtual.conf.d", "sunshine.log.2", "sunshine_state.json"):
            (destination / name).mkdir()
            (destination / name / "cert.pem").write_bytes(b"opaque pinned certificate")
        untouched = ("sunshine.conf.bak", "sunshine-virtual.conf.bak-twopass",
                     "sunshine.log.old", "sunshine.logger", "sunshine.log.1.gz")
        for name in untouched:
            (destination / name).write_bytes(b"opaque custom data")
        (destination / "host.conf").write_text("cert = sunshine.conf.d/cert.pem\n")
        for name in ("sunshine.log", "sunshine.log.1", "sunshine.log.20"):
            (destination / name).write_text("historical log")
        self.adopt()
        for name in ("sunshine.conf.d", "sunshine-virtual.conf.d", "sunshine.log.2", "sunshine_state.json"):
            self.assertEqual((destination / name / "cert.pem").read_bytes(), b"opaque pinned certificate")
        for name in untouched:
            self.assertEqual((destination / name).read_bytes(), b"opaque custom data")
        self.assertEqual((destination / "host.conf").read_text(), "cert = sunshine.conf.d/cert.pem\n")
        for name in ("host.log", "host.log.1", "host.log.20"):
            self.assertEqual((destination / name).read_text(), "historical log")

    def test_similar_filenames_and_directories_do_not_trigger_an_upgrade(self):
        destination = self.root / "porta/host"
        destination.mkdir(parents=True)
        (destination / "sunshine.conf").mkdir()
        (destination / "sunshine.log.old").write_text("custom")
        with patch.object(host, "exchange_directories", side_effect=AssertionError("unnecessary upgrade")):
            self.assertEqual(self.adopt(), (destination, "existing"))
        self.assertFalse((destination / ".branding-v1.json").exists())


class DetectionTest(unittest.TestCase):
    """No display-name guess, no other user/greeter session, fresh KWin on relogin."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.runtime = Path(self.temp.name)
        self.account = SimpleNamespace(pw_uid=os.getuid(), pw_name="fixture", pw_dir=str(self.runtime))
        self.base = host.base_environment(self.account, {})
        self.base["XDG_RUNTIME_DIR"] = str(self.runtime)
        self.sid = "42"
        self.type, self.desktop, self.remote, self.cls = "wayland", "KDE", "no", "user"
        self.listing = True
        self.owner = 's ":1.19"\n'
        self.started = host.process_start(os.getpid())
        self.socket = socket.socket(socket.AF_UNIX)
        self.socket.bind(str(self.runtime / "unusual-display"))
        self.addCleanup(self.socket.close)

    def query(self, args, **kwargs):
        """Supply realistic logind output and an explicit KWin name owner."""
        if "list-sessions" in args:
            return f"{self.sid} {os.getuid()} fixture seat0 2 active\n" if self.listing else ""
        if "show-session" in args:
            return (f"User={os.getuid()}\nType={self.type}\nClass={self.cls}\nState=active\n"
                    f"Desktop={self.desktop}\nRemote={self.remote}\nActive=yes\nLeader=777\n")
        if "GetConnectionUnixProcessID" in args:
            return f"u {os.getpid()}\n"
        return self.owner

    def shell(self):
        """Only the environment fields consumed by discovery, no desktop secrets."""
        return {"WAYLAND_DISPLAY": "unusual-display", "XDG_RUNTIME_DIR": str(self.runtime), "XDG_SESSION_ID": self.sid}

    def detect(self, shells=None):
        """Use a real private Unix socket, never the user's live compositor."""
        with patch.object(host, "process_start", return_value=self.started):
            return host.detect_session(self.account, self.base, self.query,
                                       [self.shell()] if shells is None else shells)

    def test_no_session_waits_without_guessing_wayland_zero(self):
        self.listing = False
        self.assertIsNone(self.detect())
        self.assertNotIn("WAYLAND_DISPLAY", self.base)

    def test_appearing_session_supplies_its_exact_socket(self):
        identity, env = self.detect()
        self.assertEqual(env["WAYLAND_DISPLAY"], "unusual-display")
        self.assertEqual(identity[0], self.sid)
        self.assertEqual(env["PULSE_SERVER"], f"unix:/run/user/{os.getuid()}/pulse/native")

    def test_accepts_an_absolute_display_socket_inside_the_user_runtime(self):
        shell = dict(self.shell(), WAYLAND_DISPLAY=str(self.runtime / "unusual-display"))
        self.assertEqual(self.detect([shell])[1]["WAYLAND_DISPLAY"], shell["WAYLAND_DISPLAY"])

    def test_relogin_and_compositor_restart_have_new_identity(self):
        first, _ = self.detect()
        self.sid, self.owner = "43", 's ":1.20"'
        second, _ = self.detect()
        self.assertNotEqual(first, second)
        self.owner = 's ":1.21"'
        self.assertEqual(second, self.detect()[0])  # A D-Bus reconnect alone keeps the live compositor.
        self.started = "different-process-start"
        self.assertNotEqual(second, self.detect()[0])

    def test_rejects_stale_foreign_and_missing_shell_environment(self):
        for changes in ({"XDG_SESSION_ID": "old"}, {"XDG_RUNTIME_DIR": "/not-this-user"},
                        {"WAYLAND_DISPLAY": "missing"}, {"WAYLAND_DISPLAY": "../escape"}, {"WAYLAND_DISPLAY": ""}):
            with self.subTest(changes=changes):
                self.assertIsNone(self.detect([dict(self.shell(), **changes)]))
        self.assertIsNone(self.detect([]))

    def test_rejects_greeter_x11_remote_and_non_kde(self):
        for attribute, value in (("cls", "greeter"), ("type", "x11"), ("remote", "yes"), ("desktop", "other")):
            with self.subTest(attribute=attribute):
                old = getattr(self, attribute)
                setattr(self, attribute, value)
                self.assertIsNone(self.detect())
                setattr(self, attribute, old)

    def test_requires_live_kwin_owner(self):
        self.owner = ""
        self.assertIsNone(self.detect())

    def test_base_runtime_comes_from_passwd_not_inherited_session(self):
        env = host.base_environment(self.account, {"WAYLAND_DISPLAY": "foreign", "XDG_RUNTIME_DIR": "/wrong",
                                                   "DBUS_SESSION_BUS_ADDRESS": "wrong"})
        self.assertEqual(env["XDG_RUNTIME_DIR"], f"/run/user/{os.getuid()}")
        self.assertNotIn("WAYLAND_DISPLAY", env)
        self.assertEqual(env["HOME"], self.account.pw_dir)
        self.assertEqual(env["PULSE_SERVER"], f"unix:/run/user/{os.getuid()}/pulse/native")
        self.assertEqual(env["PIPEWIRE_REMOTE"], "pipewire-0")
        self.assertEqual(env["PORTA_HOST_STATUS_FILE"], str(Path(self.account.pw_dir) / ".local/state/porta/host/streaming.json"))


class SupervisorTest(unittest.TestCase):
    """Lifecycle tests fake processes and never signal live pids."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        root = Path(self.temp.name)
        self.config = root / "host.conf"
        self.config.write_text("origin_web_ui_allowed = lan\nsystem_tray = enabled\n")
        self.base = {"PORTA_HOST_STATE_DIR": str(root / "state"), "XDG_RUNTIME_DIR": str(root),
                     "PORTA_HOST_STATUS_FILE": str(root / "porta/host/streaming.json")}
        self.detected = None
        self.events = []
        self.children = []
        self.restored = True
        self.kills = patch.object(host.os, "killpg").start()
        self.addCleanup(patch.stopall)
        self.supervisor = host.Supervisor(self.base, self.config, lambda *_: self.detected,
                                          self.spawn, self.restore, SimpleNamespace(pw_uid=os.getuid()))

    def spawn(self, args, **kwargs):
        """A deterministic child that records arguments and graceful stop ordering."""
        child = SimpleNamespace(pid=900000 + len(self.children), exit=None, args=args, env=kwargs["env"])
        child.poll = lambda: child.exit
        child.terminate = lambda: self.events.append("terminate")
        child.kill = lambda: self.events.append("kill")
        child.wait = lambda **_: setattr(child, "exit", 0)
        self.children.append(child)
        self.events.append("spawn")
        return child

    def restore(self, env):
        """Observe the exact prior environment used before a replacement starts."""
        self.events.append(("restore", env.get("WAYLAND_DISPLAY")))
        return self.restored

    def test_prelogin_listens_then_session_appears_and_relogin_refreshes(self):
        self.supervisor.step()
        self.assertEqual(len(self.children), 1)
        alias = Path(self.children[-1].env["WAYLAND_DISPLAY"])
        self.assertFalse(alias.exists())
        self.supervisor.step()
        self.assertEqual(len(self.children), 1)
        self.detected = (("first",), dict(self.base, WAYLAND_DISPLAY="display-a"))
        self.supervisor.step()
        self.assertEqual(len(self.children), 1)  # Preserve an active greeter stream.
        self.assertEqual(self.events, ["spawn"])
        self.assertEqual(alias.readlink(), Path(self.base["XDG_RUNTIME_DIR"]) / "display-a")
        self.detected = (("second",), dict(self.base, WAYLAND_DISPLAY="display-b"))
        self.supervisor.step()
        self.assertEqual(self.events[-3:], ["terminate", ("restore", str(alias)), "spawn"])
        self.assertEqual(alias.readlink(), Path(self.base["XDG_RUNTIME_DIR"]) / "display-b")
        self.assertEqual(len(self.children), 2)

    def test_transient_query_failure_does_not_interrupt_stream(self):
        display = Path(self.base["XDG_RUNTIME_DIR"]) / "display"
        with socket.socket(socket.AF_UNIX) as sock, patch.object(host, "run", return_value=""):
            sock.bind(str(display))
            node = display.stat()
            identity = ("session", "777", (os.getpid(), host.process_start(os.getpid())), node.st_dev, node.st_ino)
            self.detected = (identity, dict(self.base, WAYLAND_DISPLAY="display"))
            self.supervisor.step()
            self.detected = None  # plasmashell restart or repeated D-Bus/logind query failures.
            for _ in range(6):
                self.supervisor.step()
            self.assertEqual(len(self.children), 1)
            self.assertIsNone(self.children[0].exit)
            self.assertEqual(self.supervisor.alias.readlink(), display)
            display.unlink()  # A confirmed missing endpoint does replace the host.
            self.supervisor.step()
        self.assertEqual(len(self.children), 2)
        self.assertFalse(self.supervisor.alias.exists())
        self.assertFalse(self.supervisor.alias.is_symlink())

    def test_session_loss_requires_socket_process_or_logind_evidence(self):
        root = Path(self.base["XDG_RUNTIME_DIR"])
        display = root / "display"
        proc = root / "proc/777"
        proc.mkdir(parents=True)
        (proc / "stat").write_text("777 (kwin_wayland) S 0 " + "0 " * 17 + "321\n")
        with socket.socket(socket.AF_UNIX) as sock:
            sock.bind(str(display))
            node = display.stat()
            identity = ("session", "leader", (777, "321"), node.st_dev, node.st_ino)
            env = dict(self.base, WAYLAND_DISPLAY="display")
            for response, lost in (("", False), ("State=active", False), ("State=closing", True),
                                   ("[]", True), ('[{"session": "session"}]', False)):
                self.assertEqual(host.session_lost(identity, env, lambda *args: response, root / "proc"), lost)
            self.assertTrue(host.session_lost((*identity[:4], node.st_ino + 1),
                                              env, lambda *args: "", root / "proc"))
            (proc / "stat").write_text("777 (kwin_wayland) S 0 " + "0 " * 17 + "322\n")
            self.assertTrue(host.session_lost(identity, env, lambda *args: "", root / "proc"))
            (proc / "stat").unlink()
            self.assertTrue(host.session_lost(identity, env, lambda *args: "", root / "proc"))

    def test_failed_recovery_prevents_replacement(self):
        self.detected = (("first",), dict(self.base, WAYLAND_DISPLAY="display-a"))
        self.supervisor.step()
        self.restored = False
        self.detected = (("new",), dict(self.base, WAYLAND_DISPLAY="display-b"))
        with self.assertRaises(RuntimeError):
            self.supervisor.step()
        self.assertEqual(len(self.children), 1)

    def test_service_enforces_ui_defaults_but_honors_configured_microphone_policy(self):
        self.config.write_text("microphone_switch_default = disabled\n")
        self.supervisor.step()
        self.assertIn("origin_web_ui_allowed=pc", self.children[-1].args)
        self.assertIn("system_tray=disabled", self.children[-1].args)
        self.assertFalse(any(arg.startswith("microphone_switch_default=") for arg in self.children[-1].args))
        self.assertEqual(self.config.read_text(), "microphone_switch_default = disabled\n")

    def test_unexpected_exit_is_recovered_before_retry(self):
        self.supervisor.step()
        self.children[-1].exit = 1
        with self.assertRaises(RuntimeError):
            self.supervisor.step()
        self.assertEqual(self.events[-1], ("restore", str(self.supervisor.alias)))
        self.assertEqual(len(self.children), 1)  # systemd applies RestartSec=5.

    def test_old_alias_stays_selected_until_exact_restore_completes(self):
        self.detected = (("first",), dict(self.base, WAYLAND_DISPLAY="display-a"))
        self.supervisor.step()
        restored_targets = []
        self.supervisor.restore = lambda _: (restored_targets.append(self.supervisor.alias.readlink()), True)[1]
        self.detected = (("next",), dict(self.base, WAYLAND_DISPLAY="display-b"))
        self.supervisor.step()
        self.assertEqual(restored_targets, [Path(self.base["XDG_RUNTIME_DIR"]) / "display-a"])
        self.assertEqual(self.supervisor.alias.readlink(), Path(self.base["XDG_RUNTIME_DIR"]) / "display-b")

    def test_pending_snapshot_is_recovered_before_publishing_first_login(self):
        self.supervisor.step()
        state = Path(self.base["PORTA_HOST_STATE_DIR"]) / "kwin-exclusive.json"
        state.write_text("fixture saved recovery")
        observed = []
        self.supervisor.restore = lambda _: (observed.append(self.supervisor.alias.is_symlink()), True)[1]
        self.detected = (("first",), dict(self.base, WAYLAND_DISPLAY="display-a"))
        self.supervisor.step()
        self.assertEqual(observed, [False])
        self.assertEqual(len(self.children), 1)

    def test_reserved_alias_never_overwrites_a_regular_file(self):
        self.supervisor.alias.parent.mkdir(parents=True)
        self.supervisor.alias.write_text("preserve")
        with self.assertRaises(RuntimeError):
            host.publish_wayland_alias(self.supervisor.alias, Path("/fixture/socket"))
        self.assertEqual(self.supervisor.alias.read_text(), "preserve")


class AuthorizationTest(unittest.TestCase):
    """Root helper is own-user only, action-specific, and tied to the exact policy path."""

    def setUp(self):
        self.calls = []
        self.account = SimpleNamespace(pw_name="fixture-user", pw_uid=12345)

    def execute(self, args, **kwargs):
        """Record root operations without contacting systemd or polkit."""
        self.calls.append(args)
        return "porta-host@fixture\\x2duser.service" if "systemd-escape" in args[0] else ""

    def test_enable_disable_use_only_pkexec_caller(self):
        for action in ("enable", "disable"):
            seen = []
            lookup = lambda uid: (seen.append(uid), self.account)[1]
            self.assertEqual(ctl.admin_main([action], 0, {"PKEXEC_UID": "12345", "USER": "other"}, self.execute, lookup), 0)
            self.assertEqual(seen, [12345])
            self.assertEqual(self.calls[-1], ["/usr/bin/systemctl", action, "--now", "--", "porta-host@fixture\\x2duser.service"])

    def test_direct_nonroot_missing_and_root_callers_are_refused(self):
        for euid, env in ((1000, {"PKEXEC_UID": "12345"}), (0, {}), (0, {"PKEXEC_UID": "0"}),
                          (0, {"PKEXEC_UID": "-1"}), (0, {"PKEXEC_UID": "other"})):
            with self.subTest(euid=euid, env=env):
                with self.assertRaises(PermissionError):
                    ctl.admin_main(["enable"], euid, env, self.execute)
        self.assertEqual(self.calls, [])

    def test_other_users_and_arbitrary_commands_are_not_arguments(self):
        for argv in (["enable", "other"], ["enable", "--user=other"], ["disable", "--uid", "2"], ["restart"]):
            with self.subTest(argv=argv), contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit):
                    ctl.admin_main(argv, 0, {"PKEXEC_UID": "12345"}, self.execute)
        self.assertEqual(self.calls, [])

    def test_polkit_requires_admin_and_annotates_fixed_helper(self):
        policy = ET.parse(ROOT / "src_assets/linux/porta/org.porta.host.policy.in")
        action = policy.find("action")
        self.assertEqual(action.attrib["id"], ctl.ACTION_ID)
        self.assertTrue(all(value.text == "auth_admin_keep" for value in action.find("defaults")))
        self.assertEqual(action.find("annotate").text, "@PORTA_LIBEXEC_DIR@/porta-host-admin")

    def test_status_never_invokes_pkexec_or_reads_credentials(self):
        def execute(args, **_):
            self.calls.append(args)
            if "systemd-escape" in args[0]:
                return "porta-host@fixture.service"
            return "LoadState=loaded\nUnitFileState=enabled\nActiveState=active\nSubState=running\nMainPID=15\n"
        value = ctl.status(self.account, execute, lambda uid, pid: {"clients": ["fixture-client"], "camera_ready": True, "camera_error": None})
        self.assertTrue(value["enabled"] and value["active"] and value["streaming"])
        self.assertEqual(value["current_client"], "fixture-client")
        self.assertTrue(value["camera_ready"])
        self.assertIsNone(value["camera_error"])
        self.assertTrue(all(args[0] in ("/usr/bin/systemd-escape", "/usr/bin/systemctl") for args in self.calls))

    def test_missing_status_is_unknown_and_inactive_is_not_streaming(self):
        def execute(args, **_):
            return "porta-host@fixture.service" if "systemd-escape" in args[0] else "ActiveState=active\nMainPID=9"
        self.assertIsNone(ctl.status(self.account, execute, lambda *_: None)["streaming"])
        def inactive(args, **_):
            return "porta-host@fixture.service" if "systemd-escape" in args[0] else "ActiveState=inactive"
        self.assertFalse(ctl.status(self.account, inactive)["streaming"])


class PublicCliTest(unittest.TestCase):
    """The GUI contract elevates only mutations and emits usable JSON on denial."""

    def test_status_json_is_unprivileged(self):
        value = {"schema_version": 1, "enabled": False, "active": False, "clients": []}
        output = io.StringIO()
        with patch.object(ctl.os, "getuid", return_value=12345), patch.object(ctl, "status", return_value=value), \
                patch.object(ctl.subprocess, "run") as run, contextlib.redirect_stdout(output):
            self.assertEqual(ctl.main(["status", "--json"]), 0)
        run.assert_not_called()
        self.assertEqual(json.loads(output.getvalue()), value)

    def test_mutation_calls_only_fixed_pkexec_helper_and_action(self):
        output = io.StringIO()
        with patch.object(ctl.os, "getuid", return_value=12345), \
                patch.object(ctl, "status", return_value={"schema_version": 1, "enabled": True}), \
                patch.object(ctl.subprocess, "run", return_value=SimpleNamespace(returncode=0)) as run, \
                contextlib.redirect_stdout(output):
            self.assertEqual(ctl.main(["enable", "--json"]), 0)
        self.assertEqual(run.call_args.args[0], ["/usr/bin/pkexec", ctl.ADMIN_HELPER, "enable"])
        self.assertTrue(json.loads(output.getvalue())["enabled"])

    def test_denied_authentication_is_a_nonzero_json_result(self):
        output = io.StringIO()
        with patch.object(ctl.os, "getuid", return_value=12345), patch.object(ctl, "status") as status, \
                patch.object(ctl.subprocess, "run", return_value=SimpleNamespace(returncode=126)), \
                contextlib.redirect_stdout(output):
            self.assertEqual(ctl.main(["disable", "--json"]), 126)
        status.assert_not_called()
        self.assertEqual(json.loads(output.getvalue())["error"], "authorization_or_action_failed")

    def test_root_public_cli_is_rejected_before_any_operation(self):
        with patch.object(ctl.os, "getuid", return_value=0), patch.object(ctl.subprocess, "run") as run, \
                contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            ctl.main(["enable", "--json"])
        run.assert_not_called()

    def test_execution_errors_never_echo_private_exception_contents(self):
        def fail():
            """Simulate a filesystem/command failure containing private text."""
            raise OSError("fixture-private-text")
        output = io.StringIO()
        with contextlib.redirect_stderr(output):
            self.assertEqual(ctl.entry(fail), 1)
        self.assertNotIn("fixture-private-text", output.getvalue())
        self.assertEqual(json.loads(output.getvalue())["error"], "OSError")


class RuntimePreparationTest(unittest.TestCase):
    """The pre-login root helper derives numeric instances and never changes account settings."""

    def test_root_prepares_exact_nss_uid_without_enabling_linger(self):
        calls = []
        with patch.object(ctl.pwd, "getpwnam", return_value=SimpleNamespace(pw_uid=12345)) as lookup:
            self.assertEqual(ctl.runtime_main(["--", "fixture-user"], 0,
                                             lambda args, **kwargs: calls.append(args), provision=lambda: {"ready": True}), 0)
        lookup.assert_called_once_with("fixture-user")
        self.assertEqual(calls, [["/usr/bin/systemctl", "start", "user@12345.service"]])

    def test_nonroot_cannot_prepare_any_user_manager(self):
        calls = []
        with self.assertRaises(PermissionError):
            ctl.runtime_main(["fixture-user"], 12345, lambda args, **kwargs: calls.append(args))
        self.assertEqual(calls, [])

    def test_camera_failure_does_not_prevent_host_start(self):
        with patch.object(ctl.pwd, "getpwnam", return_value=SimpleNamespace(pw_uid=12345)), \
                contextlib.redirect_stderr(io.StringIO()) as output:
            result = ctl.runtime_main(["fixture-user"], 0, lambda *args, **kwargs: None,
                                      provision=lambda: {"ready": False, "error": "module_unavailable"})
        self.assertEqual(result, 0)
        self.assertIn("module_unavailable", output.getvalue())

    def test_camera_runtime_filesystem_failure_is_soft(self):
        def failure():
            raise PermissionError("private path")
        with patch.object(ctl.pwd, "getpwnam", return_value=SimpleNamespace(pw_uid=12345)), \
                contextlib.redirect_stderr(io.StringIO()) as output:
            self.assertEqual(ctl.runtime_main(["fixture-user"], 0, lambda *args, **kwargs: None,
                                              provision=failure), 0)
        self.assertNotIn("private path", output.getvalue())

    def test_root_account_is_not_a_desktop_target(self):
        calls = []
        with patch.object(ctl.pwd, "getpwnam", return_value=SimpleNamespace(pw_uid=0)), self.assertRaises(PermissionError):
            ctl.runtime_main(["fixture-user"], 0, lambda args, **kwargs: calls.append(args))
        self.assertEqual(calls, [])


class StatusIdentityTest(unittest.TestCase):
    """A stale status file cannot advertise a disconnected client after host death/pid reuse."""

    def test_pre_camera_host_status_preserves_clients_after_package_upgrade(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            proc = root / "proc/51"
            proc.mkdir(parents=True)
            (proc / "stat").write_text("51 (porta host) S 40 " + "0 " * 17 + "321\n")
            stream = root / "streaming.json"
            data = {"pid": 51, "start_ticks": "321", "clients": ["fixture-client"]}
            stream.write_text(json.dumps(data))
            read = lambda uid, pid: ctl.streaming_status(uid, pid, root / "proc", root)
            self.assertEqual(read(os.getuid(), 40), {
                "clients": ["fixture-client"], "camera_ready": False, "camera_error": "status_unknown"})
            execute = lambda args: "porta-host@fixture.service" if "systemd-escape" in args[0] else \
                "LoadState=loaded\nUnitFileState=enabled\nActiveState=active\nSubState=running\nMainPID=40\n"
            value = ctl.status(SimpleNamespace(pw_uid=os.getuid(), pw_name="fixture"), execute, read)
            self.assertTrue(value["streaming"])
            self.assertEqual(value["current_client"], "fixture-client")
            self.assertEqual(value["camera_error"], "status_unknown")
            data["clients"] = []
            stream.write_text(json.dumps(data))
            self.assertFalse(ctl.status(SimpleNamespace(pw_uid=os.getuid(), pw_name="fixture"), execute, read)["streaming"])
            self.assertIsNone(read(os.getuid(), 41))
            for invalid in ({"start_ticks": "320"}, {"clients": [7]}, {"camera_error": None},
                            {"camera_ready": "true"}, {"camera_ready": None, "camera_error": None}):
                stream.write_text(json.dumps(dict(data, **invalid)))
                self.assertIsNone(read(os.getuid(), 40))

    def test_status_requires_parent_start_ticks_and_owner(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            stream = root / "porta/host/streaming.json"
            stream.parent.mkdir(parents=True)
            proc = root / "proc/51"
            proc.mkdir(parents=True)
            (proc / "stat").write_text("51 (porta host) S 40 " + "0 " * 17 + "321\n")
            data = {"pid": 51, "start_ticks": "321", "clients": ["fixture-client"], "camera_ready": True, "camera_error": None}
            stream.write_text(json.dumps(data))
            self.assertEqual(ctl.streaming_status(os.getuid(), 40, root / "proc", stream.parent), {"clients": ["fixture-client"], "camera_ready": True, "camera_error": None})
            self.assertIsNone(ctl.streaming_status(os.getuid(), 41, root / "proc", stream.parent))
            for ready, error in (("true", None), (True, "failed"), (False, 7), (False, "x" * 257)):
                stream.write_text(json.dumps(dict(data, camera_ready=ready, camera_error=error)))
                self.assertIsNone(ctl.streaming_status(os.getuid(), 40, root / "proc", stream.parent))
            data["start_ticks"] = "320"
            stream.write_text(json.dumps(data))
            self.assertIsNone(ctl.streaming_status(os.getuid(), 40, root / "proc", stream.parent))

    def test_status_survives_removal_of_the_user_runtime_directory(self):
        with tempfile.TemporaryDirectory() as directory:
            home = Path(directory)
            runtime = home / "runtime"
            runtime.mkdir()
            state = home / ".local/state/porta/host/streaming.json"
            state.parent.mkdir(parents=True)
            state.write_text(json.dumps({"pid": 51, "start_ticks": "321", "clients": ["fixture-client"], "camera_ready": True, "camera_error": None}))
            proc = home / "proc/51"
            proc.mkdir(parents=True)
            (proc / "stat").write_text("51 (porta host) S 40 " + "0 " * 17 + "321\n")
            runtime.rmdir()
            with patch.object(ctl.pwd, "getpwuid", return_value=SimpleNamespace(pw_dir=str(home))):
                self.assertEqual(ctl.streaming_status(os.getuid(), 40, home / "proc"), {"clients": ["fixture-client"], "camera_ready": True, "camera_error": None})


class RecoveryTest(unittest.TestCase):
    """A missing desktop defers saved state without blocking pre-login networking."""

    def test_no_snapshot_needs_no_guardian_process(self):
        with tempfile.TemporaryDirectory() as directory, patch.object(host.subprocess, "run") as run:
            env = {"PORTA_HOST_STATE_DIR": directory}
            self.assertTrue(host.restore_environment(env))
            run.assert_not_called()

    def test_absent_old_socket_keeps_snapshot_for_next_login(self):
        with tempfile.TemporaryDirectory() as directory, patch.object(host.subprocess, "run") as run:
            root = Path(directory)
            snapshot = root / "kwin-exclusive.json"
            snapshot.write_text("fixture retained state")
            env = {"PORTA_HOST_STATE_DIR": directory, "XDG_RUNTIME_DIR": directory, "WAYLAND_DISPLAY": "gone"}
            self.assertTrue(host.restore_environment(env))
            self.assertEqual(snapshot.read_text(), "fixture retained state")
            run.assert_not_called()

    def test_live_socket_runs_fixed_guardian_with_original_environment(self):
        with tempfile.TemporaryDirectory() as directory, patch.object(host.subprocess, "run") as run:
            root = Path(directory)
            (root / "kwin-effects.json").write_text("fixture")
            with socket.socket(socket.AF_UNIX) as sock:
                sock.bind(str(root / "display"))
                env = {"PORTA_HOST_STATE_DIR": directory, "XDG_RUNTIME_DIR": directory, "WAYLAND_DISPLAY": "display"}
                run.return_value.returncode = 0
                self.assertTrue(host.restore_environment(env))
                self.assertEqual(run.call_args.args[0], ["/usr/bin/python3", "-I", host.GUARDIAN, "restore"])
                self.assertEqual(run.call_args.kwargs["env"], env)
                run.return_value.returncode = 1
                self.assertFalse(host.restore_environment(env))


class OptimusTest(unittest.TestCase):
    """Startup-only hardware preference, without changing the encoder/capture loop."""

    def test_intel_panel_laptop_prefers_vaapi_but_desktop_and_explicit_settings_stay_automatic(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            config = root / "host.conf"
            config.write_text("")
            for card, name, vendor, primary in (("card0", "renderD128", "0x8086", "1"),
                                                 ("card1", "renderD129", "0x10de", "0")):
                device = root / "drm" / name / "device"
                device.mkdir(parents=True)
                (device / "drm" / card).mkdir(parents=True)
                (device / "vendor").write_text(vendor)
                (device / "boot_vga").write_text(primary)
                (root / name).touch()
            for name, status in (("card0-eDP-1", "disconnected"), ("card0-HDMI-A-1", "disconnected"),
                                 ("card1-DP-1", "connected"), ("card1-HDMI-A-1", "connected")):
                connector = root / "drm" / name
                connector.mkdir()
                (connector / "status").write_text(status)
            self.assertEqual(host.optimus_arguments(config, root / "drm", root), [])
            for panel in ("eDP-1", "LVDS-1", "DSI-1"):
                connector = root / "drm" / ("card0-" + panel)
                connector.mkdir(exist_ok=True)
                (connector / "status").write_text("connected")
                self.assertEqual(host.optimus_arguments(config, root / "drm", root),
                                 ["encoder=vaapi", "adapter_name=" + str(root / "renderD128")])
                (connector / "status").write_text("disconnected")
            (root / "drm/card0-eDP-1/status").write_text("connected")
            for option in ("encoder = nvenc", "adapter_name = /explicit/device"):
                config.write_text(option)
                self.assertEqual(host.optimus_arguments(config, root / "drm", root), [])
            config.write_text("")
            (root / "drm/renderD128/device/boot_vga").write_text("0")
            self.assertEqual(host.optimus_arguments(config, root / "drm", root), [])





class LocalControlCliTest(unittest.TestCase):
    """Local actions use IPC, keep the PIN on stdin and never elevate."""

    def test_response_limit_includes_newline(self):
        for size in (65536, 65537):
            with self.subTest(size=size), tempfile.TemporaryDirectory() as directory:
                runtime = Path(directory)
                runtime.chmod(0o700)
                path = runtime / "porta-host.sock"
                with socket.socket(socket.AF_UNIX) as server:
                    server.bind(str(path))
                    path.chmod(0o600)
                    server.listen(1)
                    base = b'{"schema_version":1,"ok":true}'
                    response = base + b' ' * (size - len(base) - 1) + b'\n'

                    def serve():
                        with server.accept()[0] as peer:
                            peer.recv(4096)
                            peer.sendall(response)

                    worker = threading.Thread(target=serve)
                    worker.start()
                    try:
                        with patch.dict(os.environ, {"XDG_RUNTIME_DIR": directory}):
                            if size == 65536:
                                self.assertTrue(ctl.local_request({"action": "state"}, timeout=2)["ok"])
                            else:
                                with self.assertRaises(ValueError):
                                    ctl.local_request({"action": "state"}, timeout=2)
                    finally:
                        worker.join(2)
                    self.assertFalse(worker.is_alive())

    def test_approve_reads_stdin_and_uses_only_local_ipc(self):
        output = io.StringIO()
        payload = SimpleNamespace(buffer=io.BytesIO(b'{"pin":"1234","name":"Peer"}'))
        with patch.object(ctl.sys, "stdin", payload), patch.object(ctl, "local_request", return_value={"schema_version": 1, "ok": True}) as ipc, \
                patch.object(ctl.subprocess, "run") as run, contextlib.redirect_stdout(output):
            self.assertEqual(ctl.main(["pairing", "approve", "a" * 32, "--json"]), 0)
        run.assert_not_called()
        ipc.assert_called_once_with({"action": "pairing.approve", "id": "a" * 32, "pin": "1234", "name": "Peer"})
        self.assertNotIn("1234", output.getvalue())

    def test_remove_reject_and_end_are_unprivileged(self):
        for args in (["clients", "remove", "client"], ["pairing", "reject", "b" * 32], ["session", "end"], ["pairing", "list"], ["clients", "list"]):
            with patch.object(ctl, "local_request", return_value={"schema_version": 1, "ok": True}) as ipc, \
                    patch.object(ctl.subprocess, "run") as run, contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(ctl.main([*args, "--json"]), 0)
            run.assert_not_called()
            self.assertEqual(ipc.call_args.args[0]["action"], ".".join(args[:2]))

    def test_endpoint_refuses_unsafe_runtime_or_socket_without_connecting(self):
        with tempfile.TemporaryDirectory() as directory:
            with patch.dict(os.environ, {"XDG_RUNTIME_DIR": directory}), patch.object(ctl.socket, "socket") as connection:
                Path(directory).chmod(0o755)
                with self.assertRaises(PermissionError): ctl.local_request({"action": "state"})
                Path(directory).chmod(0o700)
                path = Path(directory) / "porta-host.sock"
                path.write_text("keep")
                with self.assertRaises(PermissionError): ctl.local_request({"action": "state"})
                connection.assert_not_called()
                self.assertEqual(path.read_text(), "keep")

    def test_invalid_pairing_payload_errors_do_not_echo_it(self):
        payload = SimpleNamespace(buffer=io.BytesIO(b'{"pin":"private-invalid'))
        output = io.StringIO()
        with patch.object(ctl.sys, "stdin", payload), contextlib.redirect_stderr(output):
            self.assertEqual(ctl.entry(lambda: ctl.main(["pairing", "approve", "a" * 32, "--json"])), 1)
        self.assertNotIn("private-invalid", output.getvalue())


if __name__ == "__main__":
    unittest.main()
