#!/usr/bin/python3
"""Own-user Porta hosting control and the narrowly scoped polkit root entry point.

The public CLI never reads credentials or sends HTTP requests. The privileged
entry point has no user/unit/path parameter and relies exclusively on the uid
recorded by pkexec after authenticating org.porta.host.manage.
"""
import argparse
import json
import os
from pathlib import Path
import pwd
import socket
import stat
import struct
import subprocess
import sys

try:
    from porta_paths import ADMIN_HELPER
except ImportError:
    ADMIN_HELPER = "/usr/libexec/porta/porta-host-admin"

ACTION_ID = "org.porta.host.manage"
LOCAL_CONTROL_RESPONSE_LIMIT = 65536  # Includes the terminating newline; matches porta_ipc.h.


def command(args, timeout=10):
    """Run an absolute command without a shell; do not forward caller environment."""
    return subprocess.run(args, check=True, text=True, capture_output=True, timeout=timeout,
                          env={"PATH": "/usr/sbin:/usr/bin:/sbin:/bin", "LANG": "C.UTF-8"}).stdout.strip()


def unit_name(account, execute=command):
    """Escape a passwd login name into a fixed system-service template."""
    return execute(["/usr/bin/systemd-escape", "--template=porta-host@.service", "--", account.pw_name])


def calling_account(euid=None, environ=None, lookup=pwd.getpwuid):
    """Accept only pkexec's non-root invoking uid; no caller-selected user option exists."""
    if (os.geteuid() if euid is None else euid) != 0:
        raise PermissionError("privileged helper must be invoked through pkexec")
    env = os.environ if environ is None else environ
    raw = env.get("PKEXEC_UID", "")
    if not raw.isascii() or not raw.isdecimal() or int(raw) <= 0:
        raise PermissionError("missing non-root pkexec caller")
    return lookup(int(raw))


def process_identity(pid, proc=Path("/proc")):
    """Read ppid and start ticks, avoiding reused pids and names containing spaces."""
    fields = (proc / str(pid) / "stat").read_text().rsplit(")", 1)[1].split()
    return int(fields[1]), fields[19]


def streaming_status(uid, main_pid, proc=Path("/proc"), directory=None):
    """Read non-secret state only when its publishing host belongs to this supervisor."""
    try:
        root = Path(pwd.getpwuid(uid).pw_dir) / ".local/state/porta/host" if directory is None else directory
        path = root / "streaming.json"
        if path.stat().st_uid != uid or path.stat().st_size > 65536:
            return None
        value = json.loads(path.read_text())
        pid = value["pid"]
        parent, started = process_identity(pid, proc)
        if parent != main_pid or str(value["start_ticks"]) != started or (proc / str(pid)).stat().st_uid != uid:
            return None
        clients = value["clients"]
        if not isinstance(clients, list) or any(not isinstance(name, str) for name in clients):
            return None
        # Hosts predating camera status still publish trustworthy streaming state.
        if "camera_ready" not in value and "camera_error" not in value:
            return {"clients": clients, "camera_ready": False, "camera_error": "status_unknown"}
        ready, error = value.get("camera_ready"), value.get("camera_error")
        if type(ready) is not bool or (error is not None and
                (not isinstance(error, str) or len(error) > 256)) or (ready and error is not None):
            return None
        return {"clients": clients, "camera_ready": ready, "camera_error": error}
    except (OSError, ValueError, KeyError, TypeError, IndexError):
        return None


def status(account=None, execute=command, read_streaming=streaming_status):
    """Return versioned GUI-facing status without elevating or reading pairing state."""
    account = account or pwd.getpwuid(os.getuid())
    unit = unit_name(account, execute)
    text = execute(["/usr/bin/systemctl", "show", unit, "--no-pager",
                    "-p", "LoadState", "-p", "UnitFileState", "-p", "ActiveState",
                    "-p", "SubState", "-p", "MainPID"])
    data = dict(line.split("=", 1) for line in text.splitlines() if "=" in line)
    active = data.get("ActiveState") == "active"
    streaming = read_streaming(account.pw_uid, int(data.get("MainPID", "0"))) if active else None
    clients = streaming["clients"] if streaming is not None else (None if active else [])
    return {"schema_version": 1, "unit": unit, "installed": data.get("LoadState") == "loaded",
            "enabled": data.get("UnitFileState") in ("enabled", "enabled-runtime"),
            "active": active, "state": data.get("ActiveState", "unknown"),
            "substate": data.get("SubState", "unknown"),
            "streaming": bool(clients) if clients is not None else None,
            "clients": clients, "current_client": clients[0] if clients else None,
            "camera_ready": streaming["camera_ready"] if streaming else False,
            "camera_error": streaming["camera_error"] if streaming else
                            ("status_unknown" if active else "hosting_inactive")}


def action_parser(description):
    """Use strict action-only parsing: user, unit, uid and arbitrary command arguments fail."""
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("action", choices=("enable", "disable"))
    return parser


def admin_main(argv=None, euid=None, environ=None, execute=command, lookup=pwd.getpwuid):
    """Enable/disable exactly the authenticated invoking user's service, as root."""
    args = action_parser(__doc__).parse_args(argv)
    account = calling_account(euid, environ, lookup)
    unit = unit_name(account, execute)
    execute(["/usr/bin/systemctl", args.action, "--now", "--", unit], timeout=180)
    return 0


def runtime_main(argv=None, euid=None, execute=command, provision=None):
    """Prepare the instance user's manager at boot, equivalent to user@UID.service Wants.

    systemd cannot expand a login-name instance into a numeric user@ instance.
    This root-only ExecStartPre performs that lookup without changing linger or
    any account settings. It is not a setuid program or a polkit entry point.
    """
    parser = argparse.ArgumentParser(description=runtime_main.__doc__)
    parser.add_argument("user")
    args = parser.parse_args(argv)
    if (os.geteuid() if euid is None else euid) != 0:
        raise PermissionError("runtime preparation is a system-service operation")
    account = pwd.getpwnam(args.user)
    if account.pw_uid <= 0:
        raise PermissionError("a non-root desktop user is required")
    execute(["/usr/bin/systemctl", "start", f"user@{account.pw_uid}.service"], timeout=90)
    try:
        if provision is None:
            from porta_camera import ensure_device
            provision = ensure_device
        camera = provision()
        if not camera["ready"]:
            print("Porta camera unavailable: " + camera["error"], file=sys.stderr)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        # Camera preparation is optional; desktop and microphone must still start.
        print("Porta camera unavailable: " + type(error).__name__, file=sys.stderr)
    return 0


def local_request(value, timeout=310):
    """Authenticate both ends by uid. Never read host credentials or use TCP."""
    runtime = Path(os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}"))
    info = runtime.lstat()
    if not stat.S_ISDIR(info.st_mode) or info.st_uid != os.getuid() or stat.S_IMODE(info.st_mode) != 0o700:
        raise PermissionError("unsafe runtime directory")
    path = runtime / "porta-host.sock"
    info = path.lstat()
    if not stat.S_ISSOCK(info.st_mode) or info.st_uid != os.getuid() or stat.S_IMODE(info.st_mode) != 0o600:
        raise PermissionError("unsafe host endpoint")
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as connection:
        connection.settimeout(timeout)
        connection.connect(str(path))
        _, uid, _ = struct.unpack("3i", connection.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, struct.calcsize("3i")))
        if uid != os.getuid():
            raise PermissionError("unexpected host owner")
        payload = json.dumps(value).encode() + b"\n"
        if len(payload) > 4096:
            raise ValueError("request too large")
        connection.sendall(payload)
        data = bytearray()
        while len(data) <= LOCAL_CONTROL_RESPONSE_LIMIT:
            chunk = connection.recv(4096)
            if not chunk:
                break
            data.extend(chunk)
            if b"\n" in chunk:
                break
        if not data.endswith(b"\n") or len(data) > LOCAL_CONTROL_RESPONSE_LIMIT:
            raise ValueError("invalid host response")
        result = json.loads(data)
        if not isinstance(result, dict) or result.get("schema_version") != 1 or type(result.get("ok")) is not bool:
            raise ValueError("invalid host response")
        return result


def main(argv=None):
    """Public CLI: service changes use polkit; own-user controls use private IPC."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("status", "enable", "disable", "pairing", "clients", "session"))
    parser.add_argument("--json", action="store_true", help="emit schema-versioned JSON")
    parser.add_argument("operation", nargs="?", choices=("list", "approve", "reject", "remove", "end"))
    parser.add_argument("id", nargs="?")
    args = parser.parse_args(argv)
    if args.action in ("pairing", "clients", "session"):
        allowed = {"pairing": ("list", "approve", "reject"), "clients": ("list", "remove"), "session": ("end",)}
        if args.operation not in allowed[args.action] or bool(args.id) != (args.operation in ("approve", "reject", "remove")):
            parser.error("invalid local control operation")
        request = {"action": args.action + "." + args.operation}
        if args.id:
            request["id"] = args.id
        if args.operation == "approve":
            # PINs must never appear in process arguments or diagnostics.
            payload = sys.stdin.buffer.read(2049)
            if len(payload) > 2048:
                raise ValueError("invalid approval payload")
            approval = json.loads(payload)
            request.update(pin=approval["pin"], name=approval["name"])
        value = local_request(request)
        print(json.dumps(value))
        return 0 if value["ok"] else 1
    if args.operation or args.id:
        parser.error("unexpected operation")
    if os.getuid() == 0:
        parser.error("run as the desktop user; enable/disable request admin authentication")
    if args.action != "status":
        result = subprocess.run(["/usr/bin/pkexec", ADMIN_HELPER, args.action], check=False)
        if result.returncode:
            if args.json:
                print(json.dumps({"schema_version": 1, "ok": False, "error": "authorization_or_action_failed",
                                  "exit_code": result.returncode}))
            return result.returncode
    value = status()
    value.update(pairings=[], linked_clients=[], local_control=False)
    if value.get("active", False):
        try:
            local = local_request({"action": "state"}, timeout=1)
            if local["ok"]:
                value.update(pairings=local["pairings"], linked_clients=local["clients"], local_control=True)
        except (OSError, ValueError, KeyError):
            pass
    if args.json:
        print(json.dumps(value))
    else:
        print(f"Hosting {'enabled' if value['enabled'] else 'disabled'}; {value['state']}")
        if value["clients"]:
            # Client names are untrusted text; JSON escaping prevents terminal controls.
            print("Streaming clients: " + json.dumps(value["clients"], ensure_ascii=True))
    return 0


def entry(function):
    """Report a stable machine-readable error without including environment or file contents."""
    try:
        return function()
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        print(json.dumps({"schema_version": 1, "ok": False, "error": type(error).__name__}), file=sys.stderr)
        return 1
