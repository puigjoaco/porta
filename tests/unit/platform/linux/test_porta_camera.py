#!/usr/bin/python3
"""Fake command/ioctl provisioning tests: never load modules or open real devices."""
from concurrent.futures import ThreadPoolExecutor
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[4]
spec = importlib.util.spec_from_file_location("porta_camera", ROOT / "src_assets/linux/porta/porta_camera.py")
camera = importlib.util.module_from_spec(spec)
spec.loader.exec_module(camera)


class ProvisionTest(unittest.TestCase):
    """Each fixture has a private runtime and a kernel-shaped fake boundary."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / "run"
        self.devices = {42: ("Sunshine Camera", 42), 50: ("Samsung Intel Camera", 50)}
        self.adds = []
        self.commands = []
        self.timeouts = []
        fixture = self

        class FakeControl:
            """Simulate CTL_ADD automatic numbering and CTL_QUERY."""
            def __enter__(self):
                return self

            def __exit__(self, *_):
                pass

            def add(self):
                number = next(n for n in range(256) if n not in fixture.devices)
                fixture.devices[number] = (camera.LABEL, 1000 + number)
                fixture.adds.append(number)
                return number

            def query(self, number):
                return number, fixture.devices[number][0], 0

        self.control = FakeControl

    def inspect(self, number):
        """A changed lifetime ID represents number reuse by a foreign device."""
        label, inode = self.devices[number]
        if label != camera.LABEL:
            raise ValueError("foreign device")
        return {"number": number, "sysfs_inode": inode, "rdev": number + 100}

    def run_ensure(self, **overrides):
        """Invoke production serialization with private fake side effects."""
        args = dict(directory=self.root, execute=lambda args, **kw: self.commands.append(args),
                    control=self.control, inspect=self.inspect, timeout=self.timeouts.append,
                    ffmpeg=Path("/usr/bin/python3"), owner=os.geteuid(), loaded=self.root)
        args.update(overrides)
        return camera.ensure_device(**args)

    def test_automatic_number_repeat_and_foreign_devices(self):
        foreign = dict(self.devices)
        self.assertEqual(self.run_ensure(), {"ready": True, "error": None})
        self.assertTrue(self.run_ensure()["ready"])
        self.assertEqual(self.adds, [0])
        self.assertTrue(all(self.devices[n] == value for n, value in foreign.items()))
        self.assertEqual(self.commands, [["/usr/sbin/modprobe", "v4l2loopback"]] * 2)
        self.assertEqual((self.root / "device.json").stat().st_mode & 0o777, 0o644)

    def test_concurrent_starts_create_one_device(self):
        with ThreadPoolExecutor(max_workers=8) as pool:
            results = list(pool.map(lambda _: self.run_ensure(), range(16)))
        self.assertTrue(all(value["ready"] for value in results))
        self.assertEqual(self.adds, [0])

    def test_stale_manifest_never_adopts_or_changes_foreign_device(self):
        self.run_ensure()
        self.devices[0] = ("Foreign Camera", 9999)
        self.assertTrue(self.run_ensure()["ready"])
        self.assertEqual(self.devices[0], ("Foreign Camera", 9999))
        self.assertEqual(self.adds, [0, 1])

    def test_same_label_new_lifetime_is_not_our_device(self):
        self.run_ensure()
        self.devices[0] = (camera.LABEL, 9999)
        self.run_ensure()
        self.assertEqual(self.adds, [0, 1])

    def test_first_load_skips_default_device_only_when_unconfigured(self):
        for config, expected in (("alias foo bar\n", ["/usr/sbin/modprobe", "v4l2loopback", "devices=0"]),
                                 ("options v4l2loopback devices=1 video_nr=50\n",
                                  ["/usr/sbin/modprobe", "v4l2loopback"])):
            commands = []

            def execute(args, config=config, commands=commands, **kwargs):
                commands.append(args)
                return subprocess.CompletedProcess(args, 0, stdout=config)
            self.run_ensure(execute=execute, loaded=self.root / "not-loaded")
            self.assertEqual(commands, [["/usr/sbin/modprobe", "--showconfig"], expected])

    def test_module_missing_is_soft_and_persisted(self):
        def missing(*args, **kwargs):
            raise subprocess.CalledProcessError(1, "modprobe", stderr="private details")
        value = self.run_ensure(execute=missing)
        self.assertEqual(value, {"ready": False, "error": "module_unavailable"})
        self.assertEqual(json.loads((self.root / "status.json").read_text()), value)
        self.assertEqual(self.adds, [])

    def test_ioctl_failure_is_soft(self):
        with patch.object(self.control, "add", side_effect=OSError("unsupported ioctl")):
            self.assertEqual(self.run_ensure()["error"], "device_create_failed")

    def test_missing_ffmpeg_then_retry_reuses_device(self):
        self.assertEqual(self.run_ensure(ffmpeg=Path("/nonexistent/ffmpeg"))["error"], "ffmpeg_missing")
        self.assertTrue(self.run_ensure()["ready"])
        self.assertEqual(self.adds, [0])

    def test_timeout_failure_is_soft_and_reuses_owned_device(self):
        def failure(number):
            raise OSError("failed control")
        self.assertEqual(self.run_ensure(timeout=failure)["error"], "device_timeout_failed")
        self.assertTrue(self.run_ensure()["ready"])
        self.assertEqual(self.adds, [0])

    def test_service_umask_still_leaves_runtime_readable(self):
        previous = os.umask(0o077)
        try:
            self.assertTrue(self.run_ensure()["ready"])
        finally:
            os.umask(previous)
        self.assertEqual(self.root.stat().st_mode & 0o777, 0o755)
        self.assertEqual((self.root / "device.json").stat().st_mode & 0o777, 0o644)

    def test_corrupt_manifest_leaves_old_device_and_allocates_new(self):
        self.run_ensure()
        (self.root / "device.json").write_text("{broken")
        self.assertTrue(self.run_ensure()["ready"])
        self.assertEqual(self.adds, [0, 1])
        self.assertEqual(self.devices[0][0], camera.LABEL)

    def test_untrusted_runtime_is_rejected(self):
        self.root.mkdir(mode=0o777)
        self.root.chmod(0o777)
        with self.assertRaises(PermissionError):
            self.run_ensure()
        self.assertEqual(self.commands, [])


class IoctlTest(unittest.TestCase):
    """Check actual ABI bytes at the ioctl boundary without opening a device."""

    def test_dynamic_add_and_query_abi(self):
        control = camera.Control()
        control.fd = 123
        with patch.object(camera.fcntl, "ioctl", return_value=17) as ioctl:
            self.assertEqual(control.add(), 17)
            fd, request, data, mutate = ioctl.call_args.args
            self.assertIsInstance(data, bytearray)
            self.assertTrue(mutate)
            self.assertEqual((fd, request, len(data)), (123, 0x40487e01, 72))
            fields = camera.CONFIG.unpack(data)
            self.assertEqual(fields[:2], (-1, -1))
            self.assertEqual(fields[2].rstrip(b"\0"), b"Porta Camera")
            self.assertEqual(fields[-1], 0)
        def query(fd, request, data, mutate):
            self.assertEqual(request, 0xc0487e03)
            self.assertEqual(camera.CONFIG.unpack(data)[0], 17)
            data[:] = camera.CONFIG.pack(17, -1, b"Porta Camera", 0, 0, 0, 0, 0, 0, 0, 0)
        with patch.object(camera.fcntl, "ioctl", side_effect=query):
            self.assertEqual(control.query(17), (17, "Porta Camera", 0))

    def test_control_node_remains_root_only(self):
        import stat
        from types import SimpleNamespace
        with patch.object(camera.os, "open", return_value=123), \
                patch.object(camera.os, "fstat", return_value=SimpleNamespace(st_mode=stat.S_IFCHR | 0o660, st_uid=0)), \
                patch.object(camera.os, "fchmod") as chmod, patch.object(camera.os, "close") as close:
            with camera.Control():
                chmod.assert_called_once_with(123, 0o600)
            close.assert_called_once_with(123)

    def test_black_timeout_control_abi(self):
        with patch.object(camera.os, "open", return_value=123), \
                patch.object(camera.os, "close") as close, patch.object(camera.fcntl, "ioctl") as ioctl:
            camera.set_timeout(17)
            fd, request, data = ioctl.call_args.args
            self.assertEqual((fd, request), (123, 0xc008561c))
            self.assertEqual(camera.struct.unpack("=Ii", data), (0x0098f902, 2000))
            close.assert_called_once_with(123)


if __name__ == "__main__":
    unittest.main()
