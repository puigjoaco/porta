# Porta Linux host integration

Porta is one application/package containing the desktop client and this host.
`SUNSHINE_BUILD_PORTA=ON` builds the host as `porta-host`. The host adds no desktop
launcher or tray. Hosting is disabled on a fresh installation and starts only
after the desktop user requests an administrator-authorized enable operation.
The default upstream Sunshine build remains available with this option off.

## Build and stage

Use `/usr` for native distro packages: executables, polkit actions, system units,
udev rules and libraries then have their standard package-manager locations.
An `/opt` application bundle would still need integration files in `/usr` and
would make the combined package harder to maintain. Do not install a build into
the live system during development.

```sh
cmake -S . -B cmake-build-porta -DSUNSHINE_BUILD_PORTA=ON \
  -DCMAKE_INSTALL_PREFIX=/usr -DSUNSHINE_ASSETS_DIR=share/porta/host \
  -DSUNSHINE_ENABLE_KWIN=ON
heavy cmake --build cmake-build-porta --parallel 6
DESTDIR="$PWD/cmake-build-porta/stage" cmake --install cmake-build-porta
```

This task supplies install rules and maintainer-script content, not a built
`.deb`. Reusing another configured build directory requires the same explicit
Porta/prefix/assets flags. `SUNSHINE_BUILD_APPIMAGE`, Flatpak and Homebrew are not
compatible with the system-host package mode.

## Package manifest and maintainer scripts

The combined `.deb` must contain the following host files, with directories and
installed programs owned by root. The scripts are ordinary executables, never
setuid. Keep the client executable, desktop launcher and icon in the same package.

| Installed path | Contents/mode |
| --- | --- |
| `/usr/bin/porta-host` | Host ELF, 0755, permitted file capabilities below |
| `/usr/bin/porta-hostctl` | Unprivileged GUI/CLI control entry point, 0755 |
| `/usr/libexec/porta/porta-host-launch` | Session supervisor/recovery entry point, 0755 |
| `/usr/libexec/porta/porta-host-admin` | Polkit root entry point, 0755 |
| `/usr/libexec/porta/porta-host-runtime` | Root-only systemd pre-start helper, 0755 |
| `/usr/libexec/porta/porta_host.py` | Supervisor/migration implementation, 0644 |
| `/usr/libexec/porta/porta_camera.py` | Root-only runtime camera provisioner, 0644 |
| `/usr/libexec/porta/porta_hostctl.py` | Control/status implementation, 0644 |
| `/usr/libexec/porta/porta_paths.py` | CMake-generated fixed package paths, 0644 |
| `/usr/lib/systemd/system/porta-host@.service` | System template, 0644 |
| `/usr/lib/systemd/system-preset/90-porta-host.preset` | Disable instances by default, 0644 |
| `/usr/share/polkit-1/actions/org.porta.host.policy` | `org.porta.host.manage`, 0644 |
| `/usr/lib/udev/rules.d/60-porta-host.rules` | uinput/uhid/controller permissions, 0644 |
| `/usr/lib/modules-load.d/porta-host.conf` | uhid boot module, 0644 |
| `/usr/share/porta/host/kwin-exclusive.py` | Crash-safe output/effects guardian |
| `/usr/share/porta/host/porta-kwin-output` | Acknowledged Wayland output helper, 0755 |
| `/usr/share/porta/host/apps.json` | Fresh Desktop-only app list; no X11 commands |
| `/usr/share/porta/host/{box,desktop,desktop-alt,steam}.png` | Upstream app art |
| `/usr/share/porta/host/shaders/` | All existing Linux OpenGL/Vulkan shader assets |
| `/usr/share/porta/host/web/` | Complete generated host-admin web assets and bundles |
| `/usr/share/porta/host/packaging/postinst` | Configured maintainer-script reference, 0755 |
| `/usr/share/icons/hicolor/scalable/apps/dev.lizardbyte.app.Sunshine.svg` | Upstream icon asset retained by existing install rules |

GNUInstallDirs controls the binary/libexec/data roots; system integration uses
`lib/` rather than a multiarch library directory. `PORTA_SYSTEM_UNIT_DIR` can
override the unit directory for a target distro. Python bytecode/cache files are
excluded from installed Linux assets. No upstream Sunshine user service,
Sunshine `.desktop`, or Sunshine metainfo is installed in Porta mode.

Merge the generated `porta/postinst` into the combined package's `postinst`:

1. `setcap cap_sys_admin,cap_sys_nice+p /usr/bin/porta-host` (require
   `libcap2-bin`; fail rather than silently ship an unusable privileged capture
   binary). Do not add ambient capabilities or make the host run as root.
2. `systemctl daemon-reload` when systemd is running.
3. Load `uinput` and `uhid` if available. Reload udev rules and trigger existing
   uinput/uhid/hidraw/input nodes, as in the supplied script.
4. Do **not** enable/start instances or apply an enable preset. Do not add the
   desktop user to global input/video/render groups. The service grants these
   groups only to its own processes. Preserve any existing explicit opt-in on
   upgrade; do not stop streams merely because a package is upgraded.

The future combined package also needs a removal policy: stop task-owned host
instances gracefully before removing their guardian/binary, then daemon-reload;
leave user configuration, pairing keys and recovery snapshots intact. Do not
delete another Sunshine deployment or turn hosting on after reinstalling.

Runtime requirements: Linux/systemd/logind, Plasma 6 Wayland (KWin screencast and
fake input), Python 3, python-dbus, PyGObject/GLib, `kscreen-doctor`, `qdbus6`,
`kreadconfig6`, PipeWire, pipewire-pulse, WirePlumber, polkit/pkexec and the existing
Sunshine libraries. CPack's Debian dependency list includes common package names;
the combined `.deb` builder must resolve their exact names on its target distro
and add the desktop client's requirements.

## Lifecycle and recovery

The instance is the systemd-escaped login user name. `%I` decodes it for `User=`
and the root-only runtime-preparation helper, which resolves the numeric uid via
NSS and starts `user@UID.service`. This replaces the old hardcoded `Wants=` without
changing linger or account settings. `%i` would break escaped names containing a
hyphen. The supervisor itself always runs as that desktop user.

The same authorized root pre-start path provisions one **Porta Camera** using
plain `modprobe v4l2loopback` and the v0.15.3 dynamic control ABI. A serialized,
root-owned `/run/porta-camera/` manifest validates number, sysfs inode and device
identity before reuse. Devices are dynamically numbered with exclusive caps and
a two-second driver null-frame timeout (whose displayed color depends on pixel
format). The control node stays root-only. Camera failures are soft and never block desktop streaming or the microphone. The package does
not provision cameras at install time, configure global module options, unload
the module or modify another device. See [phone_camera.md](phone_camera.md) for
package dependencies, real-device checks and manual retirement of the torre's
personal Sunshine Camera setup.

The supervisor derives HOME and `/run/user/UID` from passwd, then the D-Bus,
PulseAudio and PipeWire endpoints. It starts the host immediately with no guessed
Wayland display, preserving pre-login discovery/pairing/network availability.
The fresh host selects KMS startup capture explicitly, avoiding interactive
xdg-desktop-portal consent during unattended startup. Connected sleeping outputs
can probe NVENC or VAAPI by encoding a blank GPU frame without waking the panel;
real streams still require live capture. Client sessions retain the existing
promotion to an exclusive KWin virtual output after login. If KMS or its encoder
probe is unavailable, the service exits for a supervisor retry. Adopted
configurations keep their previous capture settings; an adopted automatic or
portal setting may still request interactive consent.

Porta checks `$XDG_RUNTIME_DIR/porta-outgoing.lock` once at the start of each
GameStream launch/resume request, before changing displays or starting an app.
A valid Qt lock naming a live process owned by the host's desktop user refuses
the new stream with XML status `409` and message
`Este equipo está conectado a otro dispositivo`, which Moonlight displays.
Qt's optional boot ID and executable name reject stale locks after reboot or
PID reuse by another executable. Missing runtime directories, unreadable or
malformed files and dead processes allow startup. The host never acquires or
deletes the client lock, and this check never stops an existing incoming stream.
Ordinary Sunshine builds do not perform this check.

Every two seconds it checks logind's local user Wayland sessions, reads only its
own plasmashell's selected environment fields, validates the actual Wayland socket
and asks the user bus for KWin's process. The session id, leader, KWin pid/start
time and socket inode identify a session. The child watches a private initially absent Wayland
alias under `/run/user/UID/porta/host/wayland`. First login atomically publishes the
verified socket through that alias, so an active greeter stream uses the existing
late-login recovery without restarting the host or reconnecting the client.
Logout, relogin or compositor replacement restores the old session before changing
the alias and replacing the process when needed. Missing discovery polls leave an
established host running unless logind confirms session loss/closing, the KWin
process is gone or replaced, or the selected socket is gone or changed. Remote, greeter, X11, other-user and non-Plasma
sessions are ignored. This process does no per-frame work.

`KillMode=mixed` sends the first termination signal only to the supervisor. It
allows 45 seconds for the host, then up to 50 seconds for guardian restore before
cleaning up only its own process group. `TimeoutStopSec=120` covers both operations
with headroom. `ExecStopPost` independently restores using the saved original
session environment if the supervisor crashed. The guardian waits up to 45 seconds
when forwarding to an already-running guardian. The synced exact output/window/
Plasma/effect snapshots and their boot/KWin/socket identity checks remain intact.

Recovery state lives in `~/.local/state/porta/host`, independently of Sunshine's
state. A vanished compositor leaves its snapshots intact before login. Once a
new compositor appears, its guardian safely archives foreign-session snapshots
without applying them to that desktop. A live-session restore failure preserves
the evidence and blocks creation of another host process until recovery succeeds.
If the user runtime directory disappears on logout, pre-login network service
remains available and login recreates the desktop endpoints.

## Configuration adoption and rollback

The first service start (or `porta-host-launch migrate`, as the desktop user)
creates `~/.config/porta/host`, using the user's passwd home regardless of the
caller's `HOME` or `XDG_CONFIG_HOME`, matching the system service. It copies
`~/.config/sunshine` using a synced tree and atomic staged-directory rename under a private
lock. It prefers `sunshine-virtual.conf`, then `sunshine.conf`, for `host.conf`.
The original files are never moved or deleted. An existing destination, even an
empty one, remains authoritative. A one-time branding migration copies an existing
Porta tree privately, renames legacy configs/state/logs to `host-*.conf`,
`host-state.json` and `host.log` (including numbered rotations), and rebases known
path options. Directories, config backups and similarly named custom files remain
unchanged. After syncing,
Linux `renameat2(RENAME_EXCHANGE)` publishes the complete replacement atomically.
Conflicting files survive with `.legacy-N` suffixes, existing `host.conf` wins,
and an implicit state path is pinned to the migrated active file on conflict,
preserving pairing and default admin credentials. A private marker prevents
repeated rewriting. A failed copy or exchange
leaves the original tree intact; existing certificates are never regenerated.

All pairing identity/state, admin credential hashes, certificates, private keys
and custom apps are copied without inspecting or printing their contents.
Symlinks are dereferenced into independent files. Files/directories in the new
tree are private (0600/0700); executable files retain owner execute permission.
Known host data path settings beneath the old tree
are rebased into the new tree; relative paths retain their meaning under the new
app-data directory. Deliberately external paths and arbitrary app commands are
preserved, so inspect those before retiring an external deployment. Fresh installs
offer only Desktop; existing app lists are preserved.

After review, the deployment operator can migrate an existing system host during
an agreed idle maintenance window:

1. Back up the legacy configuration, keys/state and current system unit/drop-ins
   privately. Record the current service's enabled state. Do not print state files.
2. Install the reviewed combined Porta package; installation leaves hosting off.
3. Wait for current streaming sessions to end. Stop and disable the legacy system
   host, allowing its existing guardian to restore the desktop completely. Do not
   run both hosts on the same ports. Leave the legacy binary/unit/config intact.
4. As the desktop user, run `/usr/libexec/porta/porta-host-launch migrate`. Check
   the JSON result. Privately compare hashes of copied pairing state and keys,
   rather than printing them. The adoption is one-time: do not pre-create `host/`.
5. Run `porta-hostctl enable --json`, authenticate as admin, and inspect
   `porta-hostctl status --json`. Existing clients should reconnect without pairing;
   the copied admin credential hashes remain valid at the localhost admin UI.
6. Validate pre-login discovery, late login, logout/relogin, client resize and exact
   desktop restore in a separate maintenance test. These are deployment checks,
   not permission to mutate a user's live desktop during development.

Rollback: `porta-hostctl disable --json` and wait for restore; re-enable/start the
previous legacy service with its unchanged binary/config/drop-ins and original
enabled state. Leave the independent Porta tree for inspection or an intentional
future retry. Pairings added after migration exist only in Porta's copy; reconcile
them privately if rollback must retain those new pairings. Never overwrite the
legacy keys/state automatically.

## GUI/control contract

Call `porta-hostctl status|enable|disable --json` as the desktop user. Status is
unprivileged and reads systemd state plus a private, non-secret status file at
`~/.local/state/porta/host/streaming.json` (which survives removal of the user runtime directory);
it does not read admin credentials, keys, pairing state or HTTP tokens. Enable and
disable invoke a fixed package-owned root helper through `pkexec`. The polkit
action `org.porta.host.manage` requires `auth_admin_keep` for active, inactive and
other callers. The helper accepts only `enable` or `disable` and derives the target
from pkexec's `PKEXEC_UID`; user/unit/uid/command overrides are rejected. Isolated
Python entry points ignore caller Python path/site configuration.

Successful output is one JSON object with `schema_version: 1`, `unit`, `installed`,
`enabled`, `active`, `state`, `substate`, `streaming`, `clients`, `current_client`, `camera_ready` and `camera_error`.
`streaming` is `false` for an inactive unit, or a boolean when valid host state is
available, or `null` while state is unknown. `clients` is an array of active paired
names, or `null` when unknown; `current_client` is its first item or `null`. Names
are untrusted display text, never markup. A process PID, its start ticks and its
supervisor parent must match before status is accepted, preventing stale names
after crashes or PID reuse. Multiple clients are represented without selecting a
secret certificate as an identifier. `camera_ready` is a boolean for accessible prepared camera/ffmpeg prerequisites,
not a claim of active frame delivery. `camera_error` is null when ready, or a
bounded diagnostic code such as `module_unavailable`, `device_create_failed`,
`device_timeout_failed`, `ffmpeg_missing`, `device_identity_mismatch`,
`hosting_inactive` or `status_unknown`. The host refreshes camera readiness and
its status file every second on a maintenance worker; DESCRIBE only reads the
cache. The same PID, start-time and parent validation applies to camera fields;
malformed camera fields invalidate the status record. No network service/port
is added for status.

During a package upgrade, a still-running older host may publish a status record
without either camera field. Its validated client list remains authoritative:
`streaming`, `clients` and `current_client` are preserved, while `camera_ready`
is `false` and `camera_error` is `status_unknown` until the upgraded host starts.
PID, parent, start-time, ownership, size and client validation still apply.

Failure exits nonzero. Mutation/authorization failures return JSON with
`ok: false`, `error: authorization_or_action_failed` and `exit_code`; execution
failures emit a generic JSON error on stderr. The Qt client should use process
exit status, parse stdout, and show its own friendly error. It must not invoke
`systemctl` directly or run the whole GUI as root. Running status does not prompt
for authentication.

## Defaults and limits

The Porta build defaults to `origin_web_ui_allowed=pc`, no Sunshine tray and
automatic remote-microphone default-source switching, matching Sunshine. The
service applies only the web UI and tray policies as CLI overrides so copied
legacy configuration cannot silently expose the web UI or create a second tray.
The pc-only web UI
actually binds loopback; LAN/Tailscale streaming keeps its existing wildcard or
explicit bind address, ports, encryption and client authentication. Tailscale's
CGNAT prefix remains LAN for streaming policy only.

The encoder probe still validates NVENC first, then other compiled encoders
(Vulkan if enabled, VAAPI, software). On Intel-primary/NVIDIA hybrids only, the
launcher requests VAAPI and the Intel render node if sysfs marks it boot VGA and
its DRM card drives a connected internal panel (eDP/LVDS/DSI), both vendors are
present and that render node is accessible. Explicit encoder or
adapter settings take precedence. The existing validation/fallback remains;
capture/convert/encode/input algorithms and host latency instrumentation are
unchanged. Actual Optimus hardware still needs a deployment validation.

The existing microphone guardian selects `sunshine_microphone` after live audio
arrives, remembers the previous default, and restores it when the microphone
session ends or the host crashes. A user's source selection during the stream
takes precedence. The system template runs as the selected user; the launcher
provides that user's `HOME`, `XDG_RUNTIME_DIR=/run/user/<uid>`,
`PULSE_SERVER=unix:/run/user/<uid>/pulse/native` and `PIPEWIRE_REMOTE=pipewire-0`.
The guardian inherits these addresses, including before Plasma discovery, and
uses the user's Pulse server without needing a graphical session.

Set `microphone_switch_default = disabled` in `~/.config/porta/host/host.conf` to
opt out. On first launch after upgrade, `porta-host-launch` removes only the exact
LF-terminated `microphone_switch_default = disabled` line seeded by old builds,
which previously enforced it regardless of user edits. The atomic config update
is synced before `.microphone-default-v1.json` records completion; later launches
preserve even that exact disabled line if the user adds it back. Other spellings,
comments and settings are retained. The client's LocalRoleGuard and the host's
outgoing-lock checks prevent simultaneous hosting and outgoing connections,
removing the former software feedback path. This is not acoustic echo cancellation.

Porta packages install only `src_assets/linux/porta/apps.json` (Desktop only) as
`/usr/share/porta/host/apps.json`; upstream builds retain their own app list. Fresh
host configs are seeded from that installed asset by the host's config loader,
not by the Python launcher. Existing or adopted user `apps.json` files are kept.

Only one user can own the default host ports at a time. The per-user template and
caller-only toggle do not solve simultaneous multi-user hosting; port conflicts
surface in the service journal. Older non-Plasma desktops are outside this host
mode. Sleep/resume and physical GPU hotplug require deployment testing. A host
started before login still needs a connected KMS output, DRM capture privileges
and a working encoder. VAAPI codec availability also depends on the installed
media-driver build: a listed HEVC decoding profile (`VLD`) does not imply an
encoding entrypoint (`EncSlice` or `EncSliceLP`). For example, Ubuntu's free Intel
media driver can provide H.264 encoding but only HEVC decoding on UHD 630; the
full-feature `intel-media-va-driver-non-free` build provides HEVC encoding there.

## Verification

The pure Python suite covers migration, session detection/relogin, lifecycle,
authorization, policy annotation, Optimus selection and stale status validation:

```sh
python3 tests/unit/platform/linux/test_porta_host.py
python3 tests/unit/platform/linux/test_porta_camera.py
python3 tests/unit/platform/linux/test_kwin_exclusive.py
heavy cmake-build-porta/tests/test_sunshine
heavy python3 tests/integration/linux/kwin_exclusive_nested.py
SUNSHINE_TEST_ARTIFACTS_DIR=ARTIFACT_DIR heavy python3 tests/integration/linux/kwin_recovery_nested.py
SUNSHINE_TEST_ARTIFACTS_DIR=ARTIFACT_DIR SUNSHINE_TEST_RECOVERY_WAYLAND_ALIAS=1 \
  heavy python3 tests/integration/linux/kwin_recovery_nested.py
SUNSHINE_TEST_DURATION=45 heavy python3 tests/integration/linux/kwin_latency_nested.py ARTIFACT_DIR 60
heavy python3 tests/integration/linux/porta_microphone_isolated.py ARTIFACT_DIR
python3 tests/integration/linux/porta_install_staging.py cmake-build-kwin ARTIFACT_DIR
```

Set a private `XDG_CONFIG_HOME`/`XDG_STATE_HOME` when running C++ tests directly.
The nested harnesses provide their own private D-Bus, Wayland and PipeWire
environments and clean up their process groups. Do not enable their explicit live
desktop test flags on a machine in daily use. Validate the generated unit with
`systemd-analyze verify` on a temporary named instance, substituting executable
paths into a staged/build tree when the package is not installed. This validates
unit syntax/dependencies without installing or starting it. Authentication and
actual boot/session/service operation must be tested on an expendable machine.
