#!/usr/bin/python3
"""Root-only, serialized per-device camera provisioning; never change global options.

The ioctl ABI below is from v4l2loopback v0.15.3's Linux-syscall-note header.
No REMOVE operation is used: an unverified device is always left alone.
"""
import fcntl
import json
import os
from pathlib import Path
import stat
import struct
import subprocess
import tempfile
import time

RUNTIME = Path("/run/porta-camera")
LABEL = "Porta Camera"
CONFIG = struct.Struct("=ii32sIIIIiiii")
CTL_ADD = 0x40000000 | (CONFIG.size << 16) | (ord("~") << 8) | 1
CTL_QUERY = 0xc0000000 | (CONFIG.size << 16) | (ord("~") << 8) | 3


class Control:
    """Own only a root-only v4l2loopback control descriptor, never the module."""

    def __enter__(self):
        self.fd = os.open("/dev/v4l2loopback", os.O_RDWR | os.O_CLOEXEC | os.O_NOFOLLOW)
        info = os.fstat(self.fd)
        if not stat.S_ISCHR(info.st_mode) or info.st_uid != 0:
            os.close(self.fd)
            raise PermissionError("unsafe control node")
        os.fchmod(self.fd, 0o600)
        return self

    def __exit__(self, *_):
        os.close(self.fd)

    def query(self, number):
        """Query one number; a matching label alone never establishes ownership."""
        data = bytearray(CONFIG.pack(number, -1, b"", 0, 0, 0, 0, 0, 0, 0, 0))
        fcntl.ioctl(self.fd, CTL_QUERY, data, True)
        fields = CONFIG.unpack(data)
        return fields[0], fields[2].split(b"\0", 1)[0].decode(), fields[-1]

    def add(self):
        """Let the kernel allocate a free video number, with exclusive caps."""
        data = bytearray(CONFIG.pack(-1, -1, LABEL.encode(), 0, 0, 0, 0, 0, 0, 0, 0))
        # Mutable-buffer mode preserves ioctl's integer return (the allocated nr).
        return fcntl.ioctl(self.fd, CTL_ADD, data, True)


def identity(number, sysfs=Path("/sys/class/video4linux"), dev=Path("/dev")):
    """Bind a manifest to this device lifetime, including its sysfs inode."""
    entry = sysfs / f"video{number}"
    node = dev / f"video{number}"
    info = node.stat()
    if not stat.S_ISCHR(info.st_mode) or (entry / "name").read_text().strip() != LABEL:
        raise ValueError("device identity mismatch")
    return {"number": number, "sysfs_inode": entry.stat().st_ino, "rdev": info.st_rdev}


def set_timeout(number):
    """Replace stale frames with the driver's null timeout image after 2 seconds."""
    fd = os.open(f"/dev/video{number}", os.O_RDWR | os.O_CLOEXEC | os.O_NOFOLLOW)
    try:
        # VIDIOC_S_CTRL, v4l2loopback CID_TIMEOUT (V4L2_CID_USER_BASE | 0xf000) + 2.
        fcntl.ioctl(fd, 0xc008561c, struct.pack("=Ii", 0x0098f902, 2000))
    finally:
        os.close(fd)


def atomic_json(path, value):
    """Publish bounded non-secret state readable by the unprivileged host."""
    fd, name = tempfile.mkstemp(prefix=".camera-", dir=path.parent)
    try:
        with os.fdopen(fd, "w") as stream:
            os.fchmod(stream.fileno(), 0o644)
            json.dump(value, stream)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(name, path)
    finally:
        if os.path.exists(name):
            os.unlink(name)


def ensure_device(directory=RUNTIME, execute=subprocess.run, control=Control,
                  inspect=identity, timeout=set_timeout, ffmpeg=Path("/usr/bin/ffmpeg"), owner=0,
                  loaded=Path("/sys/module/v4l2loopback")):
    """Provision at authorized host startup, failing softly with a stable error code.

    Injectable boundaries are for unprivileged tests only; the CLI accepts none.
    The runtime parent is root-owned and not writable by host users. A stale
    manifest never authorizes changing an existing device, even with our label.
    """
    if os.geteuid() != owner:
        raise PermissionError("camera provisioning requires root")
    directory.mkdir(mode=0o755, exist_ok=True)
    info = directory.lstat()
    if not stat.S_ISDIR(info.st_mode) or info.st_uid != owner or info.st_mode & 0o022:
        raise PermissionError("unsafe camera runtime directory")
    # ExecStartPre inherits the service's 0077 umask; the host needs traversal.
    directory.chmod(0o755)
    fd = os.open(directory / "lock", os.O_CREAT | os.O_RDWR | os.O_CLOEXEC | os.O_NOFOLLOW, 0o600)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX)
        error = "module_unavailable"
        state = {"ready": False, "error": error}
        try:
            environment = {"PATH": "/usr/sbin:/usr/bin:/sbin:/bin", "LANG": "C.UTF-8"}
            load = ["/usr/sbin/modprobe", "v4l2loopback"]
            if not loaded.exists():
                shown = execute(["/usr/sbin/modprobe", "--showconfig"], check=True, capture_output=True,
                                timeout=15, env=environment, text=True)
                if not any(line.startswith("options v4l2loopback ") for line in shown.stdout.splitlines()):
                    # Nobody configured the module: skip its default "Dummy video device".
                    load.append("devices=0")
            execute(load, check=True, capture_output=True, timeout=15, env=environment)
            error = "control_unavailable"
            with control() as device:
                manifest = directory / "device.json"
                owned = None
                try:
                    record = json.loads(manifest.read_text())
                    number = record["number"]
                    if type(number) is int and number >= 0 and inspect(number) == record:
                        if device.query(number) == (number, LABEL, 0):
                            owned = record
                except (OSError, ValueError, KeyError, TypeError):
                    pass
                if owned is None:
                    error = "device_create_failed"
                    number = device.add()
                    error = "device_not_ready"
                    deadline = time.monotonic() + 3
                    while True:
                        try:
                            owned = inspect(number)
                            break
                        except FileNotFoundError:
                            if time.monotonic() >= deadline:
                                raise
                            time.sleep(0.05)
                    if device.query(number) != (number, LABEL, 0):
                        raise ValueError("unexpected created device")
                    atomic_json(manifest, owned)
                error = "device_timeout_failed"
                timeout(owned["number"])
                error = "ffmpeg_missing"
                if not os.access(ffmpeg, os.X_OK):
                    raise FileNotFoundError("system ffmpeg missing")
                state = {"ready": True, "error": None}
        except (OSError, ValueError, subprocess.SubprocessError):
            state = {"ready": False, "error": error}
        atomic_json(directory / "status.json", state)
        return state
    finally:
        os.close(fd)
