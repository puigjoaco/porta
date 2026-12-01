#!/usr/bin/python3
"""Unprivileged Porta host configuration and Plasma-session supervisor.

The system service starts a network-capable host even before login. A verified
Plasma session changes its environment, never its uid or network policy. Only
children started here are signalled. This module is also imported by unit tests.
"""
import argparse
import ctypes
import fcntl
import json
import os
from pathlib import Path
import pwd
import re
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import threading
import uuid

try:
    from porta_paths import BINARY, GUARDIAN
except ImportError:  # Source-tree tests; installed entry points use fixed paths.
    BINARY = "/usr/bin/porta-host"
    GUARDIAN = "/usr/share/porta/host/kwin-exclusive.py"

ENV_KEYS = ("XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS", "WAYLAND_DISPLAY",
            "PULSE_SERVER", "PIPEWIRE_REMOTE", "XDG_SESSION_ID",
            "XDG_SESSION_TYPE", "XDG_CURRENT_DESKTOP", "XDG_CONFIG_HOME",
            "XDG_STATE_HOME", "PORTA_HOST_STATE_DIR")
PATH_KEYS = {"pkey", "cert", "credentials_file", "file_state", "file_apps", "log_path"}
FRESH_CONFIG = """# Porta host; managed independently of the desktop client.
# KMS probes never request interactive portal consent. Real client sessions
# are promoted to KWin virtual capture by the existing host backend.
capture = kms
virtual_display = enabled
virtual_display_mode = exclusive
origin_web_ui_allowed = pc
system_tray = disabled
"""


def output_json(path, value):
    """Atomically replace a private JSON file without following a target symlink."""
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    fd, name = tempfile.mkstemp(prefix="." + path.name, dir=path.parent)
    try:
        with os.fdopen(fd, "w") as stream:
            json.dump(value, stream)
            stream.write("\n")
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(name, path)
    finally:
        if os.path.exists(name):
            os.unlink(name)


def config_root(home=None):
    """Use the passwd home for both interactive migration and the system service."""
    home = Path(pwd.getpwuid(os.getuid()).pw_dir if home is None else home)
    return home / ".config"


def sync_tree(root):
    """Persist copied pairing/key data and directory entries before publishing adoption."""
    entries = list(root.rglob("*"))
    for item in [path for path in entries if path.is_file()] + sorted(
            [path for path in entries if path.is_dir()], key=lambda path: len(path.parts), reverse=True) + [root]:
        fd = os.open(item, os.O_RDONLY | os.O_NOFOLLOW)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)


def rebase_config(text, source, destination, names=None):
    """Rebase known absolute data paths and renamed relative host-owned filenames."""
    names = names or {}
    lines = []
    for line in text.splitlines(keepends=True):
        match = re.match(r"^(\s*)([a-z_]+)(\s*=\s*)([^#\r\n]*)(.*)$", line.rstrip("\r\n"))
        if match and match[2] in PATH_KEYS:
            value = match[4].strip()
            if not value:
                lines.append(line)
                continue
            candidate = Path(os.path.normpath(value))
            try:
                # Normalize lexically without following user paths outside the tree.
                relative = candidate.relative_to(Path(os.path.normpath(source))) if candidate.is_absolute() else candidate
                if relative.parts and relative.parts[0] == "..":
                    raise ValueError("external path")
            except ValueError:
                # Escaping relative paths are external too, but moving the config
                # changes their base. Preserve their original absolute target.
                if not candidate.is_absolute():
                    target = Path(os.path.abspath(source / candidate))
                    line = f"{match[1]}{match[2]}{match[3]}{target}{match[5]}\n"
            else:
                renamed = Path(names.get(str(relative), str(relative)))
                rebased = destination / renamed if candidate.is_absolute() else renamed
                if str(rebased) != value:
                    line = f"{match[1]}{match[2]}{match[3]}{rebased}{match[5]}\n"
        lines.append(line)
    return "".join(lines)


def host_filename(name):
    """Map only exact legacy config/state files and numbered log rotations."""
    fixed = {"sunshine.conf": "host-legacy.conf",
             "sunshine-virtual.conf": "host-virtual.conf",
             "sunshine_state.json": "host-state.json"}
    if name in fixed:
        return fixed[name]
    if re.fullmatch(r"sunshine\.log(?:\.[0-9]+)?", name):
        return "host.log" + name[len("sunshine.log"):]
    return None


def rename_host_files(staging, source, destination):
    """Rename legacy host-owned files in a private copy, preserving all conflicts and keys.

    Return whether any branding migration was needed. Only known config path
    options are rebased; certificate bytes, usernames and paired state are opaque.
    """
    names = {}
    for item in sorted(staging.iterdir()):
        name = item.name
        new = host_filename(name)
        if not item.is_file() or new is None:
            continue
        target = staging / new
        counter = 0
        while target.exists():
            counter += 1
            target = staging / (new + f".legacy-{counter}")
        names[name] = target.name
        item.rename(target)
    config = staging / "host.conf"
    if not config.exists():
        selected = next((staging / names[name] for name in ("sunshine-virtual.conf", "sunshine.conf")
                         if name in names), None)
        if selected:
            # Preserve both the selected configuration and the alternate one.
            shutil.copyfile(selected, config)
            config.chmod(0o600)
    migrated_state = names.get("sunshine_state.json")
    state_conflict = migrated_state is not None and migrated_state != "host-state.json"
    if state_conflict and not config.exists():
        config.write_text(FRESH_CONFIG)
        config.chmod(0o600)
    for item in staging.iterdir():
        if item.is_file() and (item.name == "host.conf" or
                               (item.name in names.values() and ".conf" in item.name)):
            original = item.read_text()
            updated = rebase_config(original, source, destination, names)
            # The runtime skips empty assignments and keeps the first non-empty one.
            explicit_state = any(match[1].strip() for match in re.finditer(
                r"^[ \t]*file_state[ \t]*=[ \t]*([^#\r\n]*)", original, re.MULTILINE))
            if state_conflict and not explicit_state:
                # The old implicit default held pairing and, unless overridden,
                # admin credentials. Pin it when a neutral filename collides.
                updated = f"file_state = {migrated_state}\n" + updated
            if updated != original:
                item.write_text(updated)
    return bool(names)


def exchange_directories(staging, destination):
    """Atomically publish an upgraded existing Linux tree, leaving its old copy at staging.

    Fail before changing either tree when atomic exchange is unavailable. The
    migration lock serializes launchers; no host process has started at this point.
    """
    libc = ctypes.CDLL(None, use_errno=True)
    rename = libc.renameat2
    rename.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
    rename.restype = ctypes.c_int
    if rename(-100, os.fsencode(staging), -100, os.fsencode(destination), 2):
        error = ctypes.get_errno()
        raise OSError(error, os.strerror(error))


def migrate(home=None):
    """Atomically adopt legacy data or upgrade filenames inside an existing Porta tree.

    A fully synced private copy is published once. Existing Porta config wins;
    every alternate config, state and log survives under a neutral filename.
    Certificates and keys are copied byte-for-byte and never regenerated. The
    original upstream directory remains untouched, including on interruption.
    """
    root = config_root(home)
    parent = root / "porta"
    destination = parent / "host"
    parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    with (parent / ".host-migration.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        existing = destination.exists()
        if existing and ((destination / ".branding-v1.json").exists() or
                         not any(p.is_file() and host_filename(p.name) is not None
                                 for p in destination.iterdir())):
            return destination, "existing"
        source = destination if existing else root / "sunshine"
        staging = Path(tempfile.mkdtemp(prefix=".host-migration-", dir=parent))
        try:
            if source.is_dir():
                # Dereference links so later pairing never writes into the legacy tree.
                shutil.copytree(source, staging, dirs_exist_ok=True, symlinks=False)
                for item in staging.rglob("*"):
                    if item.is_file():
                        item.chmod(0o600 | (item.stat().st_mode & stat.S_IXUSR))
                    elif item.is_dir():
                        item.chmod(0o700)
                rename_host_files(staging, source, destination)
                result = "existing" if existing else "copied"
            else:
                result = "fresh"
            staging.chmod(0o700)
            if not (staging / "host.conf").exists() and not existing:
                (staging / "host.conf").write_text(FRESH_CONFIG)
                (staging / "host.conf").chmod(0o600)
            if not existing:
                output_json(staging / "migration.json", {"version": 1, "result": result})
                output_json(staging / ".microphone-default-v1.json", {"version": 1})
            output_json(staging / ".branding-v1.json", {"version": 1})
            sync_tree(staging)
            if existing:
                exchange_directories(staging, destination)
            else:
                os.rename(staging, destination)
            fd = os.open(parent, os.O_DIRECTORY)
            try:
                os.fsync(fd)
            finally:
                os.close(fd)
            return destination, result
        finally:
            if staging.exists():
                shutil.rmtree(staging)


def migrate_microphone_default(destination):
    """Remove the old service-enforced seed once, retaining later user choices.

    Only the exact LF-terminated line emitted by the old FRESH_CONFIG is removed.
    New/adopted configs are already marked, preserving upstream opt-outs.
    Persist the replacement before publishing a marker; an interrupted upgrade
    can safely retry. Other settings, comments and user apps are never rewritten.
    """
    marker = destination / ".microphone-default-v1.json"
    config = destination / "host.conf"
    with (destination.parent / ".host-migration.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if marker.exists() or not config.exists():
            return
        original = config.read_bytes()
        updated = b"".join(line for line in original.splitlines(keepends=True)
                           if line != b"microphone_switch_default = disabled\n")
        if updated != original:
            fd, name = tempfile.mkstemp(prefix=".host.conf-", dir=destination)
            try:
                with os.fdopen(fd, "wb") as stream:
                    stream.write(updated)
                    stream.flush()
                    os.fsync(stream.fileno())
                os.replace(name, config)
            finally:
                if os.path.exists(name):
                    os.unlink(name)
        fd = os.open(destination, os.O_DIRECTORY)
        try:
            os.fsync(fd)
            output_json(marker, {"version": 1})
            os.fsync(fd)
        finally:
            os.close(fd)


def run(args, env=None, timeout=3):
    """Capture a bounded read-only system query; failures mean not ready yet."""
    try:
        return subprocess.run(args, env=env, check=True, capture_output=True,
                              text=True, timeout=timeout).stdout
    except (OSError, subprocess.SubprocessError):
        return ""


def properties(text):
    """Decode systemd key=value output without interpreting shell syntax."""
    return dict(line.split("=", 1) for line in text.splitlines() if "=" in line)


def plasma_sessions(uid, query=run):
    """List this uid's local user Wayland sessions, preferring the active seat."""
    sessions = []
    for line in query(["/usr/bin/loginctl", "list-sessions", "--no-legend", "--no-pager"]).splitlines():
        fields = line.split()
        if len(fields) < 2 or fields[1] != str(uid):
            continue
        sid = fields[0]
        info = properties(query(["/usr/bin/loginctl", "show-session", sid, "--no-pager",
                                 "-p", "User", "-p", "Type", "-p", "Class", "-p", "State",
                                 "-p", "Desktop", "-p", "Remote", "-p", "Active", "-p", "Leader"]))
        if (info.get("User") == str(uid) and info.get("Type") == "wayland"
                and info.get("Class") == "user" and info.get("Remote") == "no"
                and info.get("State") in ("active", "online")
                and any(name in info.get("Desktop", "").lower() for name in ("kde", "plasma"))):
            sessions.append((sid, info))
    return sorted(sessions, key=lambda item: (item[1].get("Active") != "yes", item[0]))


def process_environments(uid, proc=Path("/proc")):
    """Read only this user's plasmashell environment; never expose its other variables."""
    for entry in proc.iterdir():
        if not entry.name.isdecimal():
            continue
        try:
            if entry.stat().st_uid != uid or (entry / "comm").read_text().strip() != "plasmashell":
                continue
            values = dict(row.split(b"=", 1) for row in (entry / "environ").read_bytes().split(b"\0") if b"=" in row)
            yield {key: values[key.encode()].decode(errors="surrogateescape")
                   for key in ENV_KEYS if key.encode() in values}
        except (OSError, ValueError):
            continue  # A process can disappear during logout.


def base_environment(account, environ=None):
    """Derive runtime, Pulse and D-Bus addresses from passwd, without a desktop guess."""
    env = dict(os.environ if environ is None else environ)
    for key in ENV_KEYS + ("DISPLAY", "SESSION_MANAGER", "SUNSHINE_MIGRATE_CONFIG"):
        env.pop(key, None)
    runtime = f"/run/user/{account.pw_uid}"
    home = Path(account.pw_dir)
    env.update(HOME=str(home), USER=account.pw_name, LOGNAME=account.pw_name,
               XDG_CONFIG_HOME=str(config_root(home)), XDG_RUNTIME_DIR=runtime,
               XDG_STATE_HOME=str(home / ".local/state"),
               PORTA_HOST_STATE_DIR=str(home / ".local/state/porta/host"),
               DBUS_SESSION_BUS_ADDRESS="unix:path=" + runtime + "/bus",
               PULSE_SERVER="unix:" + runtime + "/pulse/native", PIPEWIRE_REMOTE="pipewire-0",
               PORTA_HOST_STATUS_FILE=str(home / ".local/state/porta/host/streaming.json"))
    return env


def process_start(pid, proc=Path("/proc")):
    """Read process start ticks so a reused KWin pid cannot preserve a stale session."""
    return (proc / str(pid) / "stat").read_text().rsplit(")", 1)[1].split()[19]


def detect_session(account, base, query=run, environments=None):
    """Return a verified Plasma environment and session fingerprint, or None.

    No wildcard socket selection: a real plasmashell supplies WAYLAND_DISPLAY,
    and logind binds it to a live local session. The KWin process and socket
    inode distinguish compositor restarts as well as logout/login cycles.
    """
    sessions = plasma_sessions(account.pw_uid, query)
    if not sessions:
        return None
    shells = list(process_environments(account.pw_uid) if environments is None else environments)
    runtime = Path(base["XDG_RUNTIME_DIR"])
    for sid, info in sessions:
        for shell in shells:
            if shell.get("XDG_SESSION_ID") != sid or shell.get("XDG_RUNTIME_DIR") != str(runtime):
                continue
            display = shell.get("WAYLAND_DISPLAY", "")
            if not display:
                continue
            selected = Path(display)
            if selected.is_absolute():
                path = Path(os.path.normpath(selected))
                if path.parent != runtime:
                    continue
            else:
                if selected.name != display:
                    continue
                path = runtime / display
            try:
                node = path.stat()
                if not stat.S_ISSOCK(node.st_mode) or node.st_uid != account.pw_uid:
                    continue
            except OSError:
                continue
            env = dict(base, WAYLAND_DISPLAY=display, XDG_SESSION_ID=sid,
                       XDG_SESSION_TYPE="wayland", XDG_CURRENT_DESKTOP="KDE")
            owner = query(["/usr/bin/busctl", "--user", "--no-pager", "call", "org.freedesktop.DBus",
                           "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner", "s", "org.kde.KWin"], env=env).strip()
            if owner.startswith('s ":'):
                process = query(["/usr/bin/busctl", "--user", "--no-pager", "call", "org.freedesktop.DBus",
                                 "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetConnectionUnixProcessID",
                                 "s", owner.split('"')[1]], env=env).split()
                try:
                    pid = int(process[1]) if process[0] == "u" else 0
                    started = process_start(pid)
                except (OSError, ValueError, IndexError):
                    continue
                identity = (sid, info.get("Leader"), (pid, started), node.st_dev, node.st_ino)
                return identity, env
    return None


def session_lost(identity, env, query=None, proc=Path("/proc")):
    """Confirm loss of the established endpoint; failed discovery alone is inconclusive."""
    query = run if query is None else query
    try:
        node = (Path(env["XDG_RUNTIME_DIR"]) / env["WAYLAND_DISPLAY"]).stat()
        if not stat.S_ISSOCK(node.st_mode) or (node.st_dev, node.st_ino) != identity[3:5]:
            return True
        if process_start(identity[2][0], proc) != identity[2][1]:
            return True
    except FileNotFoundError:
        return True
    except OSError:
        pass  # An inaccessible endpoint is not confirmed loss.
    state = properties(query(["/usr/bin/loginctl", "show-session", identity[0], "--no-pager", "-p", "State"]))
    if state.get("State") == "closing":
        return True
    if not state:
        # JSON distinguishes a successfully queried empty list from query failure.
        try:
            sessions = json.loads(query(["/usr/bin/loginctl", "list-sessions", "--json=short", "--no-pager"]))
            return isinstance(sessions, list) and all(item["session"] != identity[0] for item in sessions)
        except (ValueError, KeyError, TypeError):
            pass
    return False


def optimus_arguments(config, drm=Path("/sys/class/drm"), devices=Path("/dev/dri")):
    """Prefer Intel VAAPI on Intel-panel/NVIDIA laptops, unless explicitly configured.

    Selection happens once at process start. The existing encoder probe still
    validates VAAPI and falls back to other encoders if unavailable.
    """
    values = properties(config.read_text())
    values = {key.strip(): value.split("#", 1)[0].strip() for key, value in values.items()}
    if values.get("encoder") or values.get("adapter_name"):
        return []
    intel = None
    nvidia = False
    for node in sorted(drm.glob("renderD*")):
        try:
            vendor = (node / "device/vendor").read_text().strip()
            if vendor == "0x10de":
                nvidia = True
            if vendor == "0x8086" and (node / "device/boot_vga").read_text().strip() == "1":
                for card in (node / "device/drm").glob("card[0-9]*"):
                    for connector in drm.glob(card.name + "-*"):
                        if (connector.name[len(card.name) + 1:].split("-", 1)[0] in ("eDP", "LVDS", "DSI")
                                and (connector / "status").read_text().strip() == "connected"):
                            intel = devices / node.name
        except OSError:
            continue
    if nvidia and intel and os.access(intel, os.R_OK | os.W_OK):
        return ["encoder=vaapi", "adapter_name=" + str(intel)]
    return []


def recovery_pending(env):
    """Check for owned display/effect snapshots without reading their private contents."""
    directory = Path(env["PORTA_HOST_STATE_DIR"])
    return any((directory / name).exists() for name in ("kwin-exclusive.json", "kwin-effects.json"))


def restore_environment(env):
    """Recover a live desktop, or defer an absent desktop's snapshot until next login."""
    if not recovery_pending(env):
        return True
    display = env.get("WAYLAND_DISPLAY")
    if not display or not (Path(env["XDG_RUNTIME_DIR"]) / display).is_socket():
        print("porta-host: desktop absent; recovery snapshot retained for next session", flush=True)
        return True
    try:
        return subprocess.run(["/usr/bin/python3", "-I", GUARDIAN, "restore"], env=env,
                              timeout=50, check=False).returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def publish_wayland_alias(alias, target=None):
    """Publish a verified socket through a private stable alias, or remove only our link.

    The host can watch this initially absent endpoint before login. Publishing
    its target later lets the existing capture recovery keep the same stream.
    Never replace a regular file occupying the reserved runtime name.
    """
    if alias.exists() and not alias.is_symlink():
        raise RuntimeError("Porta Wayland alias is occupied by a non-symlink")
    if target is None:
        if alias.is_symlink():
            alias.unlink()
        return
    alias.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    temporary = alias.with_name(".wayland-" + uuid.uuid4().hex)
    try:
        temporary.symlink_to(target)
        os.replace(temporary, alias)
    finally:
        temporary.unlink(missing_ok=True)


class Supervisor:
    """Own a single host child; recover its desktop before any process replacement."""

    def __init__(self, base, config, detector=detect_session, spawn=subprocess.Popen,
                 restore=restore_environment, account=None):
        """Inject process/session edges so no desktop is needed for lifecycle tests."""
        self.alias = Path(base["XDG_RUNTIME_DIR"]) / "porta/host/wayland"
        self.base = dict(base, WAYLAND_DISPLAY=str(self.alias), XDG_SESSION_TYPE="wayland", XDG_CURRENT_DESKTOP="KDE")
        self.config = config
        self.detector, self.spawn, self.restore = detector, spawn, restore
        self.account = account or pwd.getpwuid(os.getuid())
        self.child = None
        self.identity = None
        self.env = self.base
        self.stopping = threading.Event()
        self.environment_file = Path(base["PORTA_HOST_STATE_DIR"]) / "session-environment.json"

    def stop_child(self):
        """Give the host and independent guardian time to restore before group cleanup."""
        if self.child is None:
            return
        if self.child.poll() is None:
            self.child.terminate()
            try:
                self.child.wait(timeout=45)
            except subprocess.TimeoutExpired:
                self.child.kill()
                self.child.wait(timeout=5)
        restored = self.restore(self.env)
        try:
            os.killpg(self.child.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        self.child = None
        if not restored:
            raise RuntimeError("Desktop recovery incomplete; recovery snapshot retained")

    def step(self):
        """Start before login, and refresh only when a verified session identity changes."""
        detected = self.detector(self.account, self.base)
        if self.child is not None and self.child.poll() is not None:
            self.stop_child()
            raise RuntimeError("Host exited; system service will retry")
        # plasmashell and D-Bus discovery may remain unavailable during a live stream.
        if detected is None and self.identity is not None and not session_lost(self.identity, self.env):
            return
        identity, env = detected if detected else (None, self.base)
        if self.child is not None and identity == self.identity:
            return
        first_login = self.child is not None and self.identity is None and identity is not None
        if not first_login:
            self.stop_child()
        # A dead compositor's snapshot remains intact before login. Once the
        # next session appears, let the guardian's identity check archive it
        # safely before this host can create any output.
        if recovery_pending(env) and not self.restore(env):
            raise RuntimeError("Pending desktop recovery failed; snapshot retained")
        target = Path(env["XDG_RUNTIME_DIR"]) / env["WAYLAND_DISPLAY"] if identity is not None else None
        publish_wayland_alias(self.alias, target)
        env = dict(env, WAYLAND_DISPLAY=str(self.alias))
        self.identity, self.env = identity, env
        output_json(self.environment_file, {key: env[key] for key in ENV_KEYS if key in env})
        if first_login:
            print("porta-host: Plasma socket selected; existing stream can recover without host restart", flush=True)
            return
        args = [BINARY, str(self.config), "origin_web_ui_allowed=pc", "system_tray=disabled",
                *optimus_arguments(self.config)]
        self.child = self.spawn(args, cwd=self.config.parent, env=env, start_new_session=True)
        print("porta-host: started with " + ("Plasma session" if identity else "no desktop session (waiting for login)"), flush=True)

    def serve(self):
        """Poll at two seconds; no frame, audio or input work runs in this supervisor."""
        try:
            while not self.stopping.is_set():
                self.step()
                self.stopping.wait(2)
        finally:
            self.stop_child()


def main(argv=None):
    """Dispatch the system service launcher and its unprivileged recovery hook."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("serve", "restore", "migrate"))
    args = parser.parse_args(argv)
    os.umask(0o077)
    if os.getuid() == 0:
        parser.error("run the launcher as the desktop user, never root")
    account = pwd.getpwuid(os.getuid())
    env = base_environment(account)
    if args.action == "restore":
        path = Path(env["PORTA_HOST_STATE_DIR"]) / "session-environment.json"
        if path.exists():
            saved = json.loads(path.read_text())
            env.update({key: value for key, value in saved.items() if key in ENV_KEYS and isinstance(value, str)})
        return 0 if restore_environment(env) else 1
    destination, result = migrate(account.pw_dir)
    migrate_microphone_default(destination)
    if args.action == "migrate":
        print(json.dumps({"schema_version": 1, "result": result, "config_dir": str(destination)}))
        return 0
    supervisor = Supervisor(env, destination / "host.conf", account=account)
    # Recover a synced snapshot left by a previous supervisor crash before a
    # new process can create another virtual output. The guardian verifies KWin's
    # boot/owner/socket identity before changing any display.
    if supervisor.environment_file.exists():
        saved = json.loads(supervisor.environment_file.read_text())
        recovery_env = dict(env)
        recovery_env.update({key: value for key, value in saved.items() if key in ENV_KEYS and isinstance(value, str)})
        if not restore_environment(recovery_env):
            return 1
    for sig in (signal.SIGTERM, signal.SIGINT):
        signal.signal(sig, lambda *_: supervisor.stopping.set())
    supervisor.serve()
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as error:
        # File contents (keys, passwords, config) never appear in error output.
        message = str(error) if isinstance(error, RuntimeError) else type(error).__name__
        print("porta-host: " + message + "; see service journal for recovery status", file=sys.stderr)
        sys.exit(1)
