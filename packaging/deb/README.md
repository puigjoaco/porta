# Porta Debian package

This builder produces one `porta` package for Ubuntu 26.04 amd64 with Plasma 6:
the `/usr/bin/porta` desktop client, its single launcher, and the optional
`porta-host` system host. Installation leaves hosting off. `scrcpy (>= 3.3)`
is recommended for Android control, and `intel-media-va-driver-non-free` for
HEVC encoding on Intel GPUs (Ubuntu's free Intel driver encodes H.264 only);
The v4l2loopback module package is recommended for the host's virtual
"Porta Camera" (created when hosting starts; streaming works without it).
`adb` is suggested. All remain external distribution packages.

## Build without installing

Run from an ordinary user account with the upstream host and client build
prerequisites already installed. The builder never installs prerequisites or
changes the running system. It requires Python 3, Git, CMake, Ninja, a CUDA 12+
toolkit, a supported C++23 compiler, qmake6, make, NASM 2.14+, dpkg-dev and binutils, plus
the development libraries documented by the two projects. Ubuntu 26.04 is the
supported build environment. Use `lintian` for the verification below.

```sh
packaging/deb/build-deb.sh
```

The default output directory is `$HOME/.cache/porta/deb-build`.
`--build-dir /absolute/scratch/path` selects another directory outside the
checkout. `--jobs 6` controls build parallelism. If installed, `heavy` wraps the
entire finite build. Nothing runs as root.

The builder exports committed `linux/`, `desktop/`, `common/` and the root
`.gitmodules` at `HEAD`, then resolves upstream dependencies at their recorded
gitlink revisions. It automatically reuses initialized dependencies from this
checkout as a read-only object cache; no other host/client checkout is needed.
Packaging files are read from the working tree for review before committing.
Source edits must be committed before building; a changed source revision
requires a new build directory. Never edit the exported source snapshot.

Downloads require network access on a first build. CMake downloads the FFmpeg
release selected by the pinned `linux/third-party/build-deps` revision from
`LizardByte/build-deps`. A prepared bundle can instead live at
`$HOME/.local/share/porta-build/ffmpeg` (automatically detected), or be supplied
with `--ffmpeg-bundle /path/to/prepared/ffmpeg`. This must match the pinned
build-deps release; the build manifest records every static archive's SHA-256.
The builder copies the bundle into the build directory before rebuilding SVT,
so the persistent toolchain bundle is never changed.

NASM is discovered at `$HOME/.local/share/porta-build/bin/nasm`, then on `PATH`.
Install NASM 2.14+ with the distribution, or build NASM from https://www.nasm.us/
and install it with `./configure --prefix="$HOME/.local/share/porta-build"`,
`make`, `make install`. `--nasm /path/to/nasm` overrides discovery. The validated
local toolchain uses NASM 3.01 at that stable location. CUDA defaults to `nvcc`
on `PATH`, then `/usr/local/cuda/bin/nvcc`; npm defaults to `npm` on `PATH`.
`--cuda-compiler` and `--npm` override them. For the npm installation used on
this machine:

```sh
packaging/deb/build-deb.sh --build-dir "$HOME/.cache/porta/deb-build" \
  --npm "$HOME/.local/share/vite-plus/package_manager/npm/11.21.3/npm/bin/npm"
```

The Debian version is `0.1.0~git<commit-date>.<commit-count>.g<short-sha>`.
Build output and dependencies stay in the selected build directory. Re-running
the command reuses object files and reconstructs the package stage. Concurrent
builds in the same directory are rejected.

## Contents and runtime dependencies

`dpkg-shlibdeps` computes shared-library dependencies from the client, host and
KWin output helper, using the build distribution's symbol information. Explicit
dependencies add Python D-Bus/GObject, polkit/pkexec, systemd/udev/kmod, Plasma 6,
KScreen, qdbus, KConfig, PipeWire/WirePlumber, Avahi discovery, Qt Wayland and QML
modules. No development libraries, CUDA toolkit, Qt bundle or private shared
libraries are shipped. All package archive ownership is `root:root`.

The pinned SVT-AV1 archive is rebuilt with compiler path mapping to remove
upstream CI home paths from assertion strings. Other host FFmpeg/codec archives
come from the matching upstream bundle; the desktop client links system FFmpeg.
Bundle hashes are included in the installed build-input manifest.

CUDA/NVENC and VAAPI are compiled in. NVIDIA's driver libraries are opened at
runtime by the upstream FFmpeg/NVENC code (`libcuda.so.1` and
`libnvidia-encode.so.1`); `CMAKE_CUDA_RUNTIME_LIBRARY=Static` satisfies compiled
kernel support without a shared CUDA runtime dependency. Package construction
fails if detected shared-library dependencies include
NVIDIA/CUDA. Intel-only installations therefore do not install NVIDIA libraries.
Hardware encoding still requires an appropriate working driver on the target.
Vulkan encoding is disabled, matching the existing validated host configuration.

See `linux/docs/porta_host.md` for the host manifest and migration contract. The
upstream host icon is retained as required by that manifest, but has no launcher
or tray. The KWin output helper is installed in `/usr/libexec/porta`, with a
compatibility symlink at its documented `/usr/share/porta/host` asset path.
Only `app.porta.desktop` is installed. The package retains complete
upstream license/notice texts under `/usr/share/doc/porta/third-party-notices`.
This includes NVIDIA's CUDA license for the statically linked kernel runtime.
The two narrowly scoped lintian embedded-library overrides document the host's
requirement for FFmpeg's private coded-bitstream API, unavailable from system
FFmpeg. No other errors are suppressed.

## Lifecycle

The maintainer scripts never call service enable, start, restart or preset on
installation or upgrade, and use no `deb-systemd-helper`. `postinst configure`
requires successful `setcap cap_sys_admin,cap_sys_nice+p /usr/bin/porta-host`,
reloads systemd when running, attempts to load uinput/uhid, and reloads/triggers
the relevant udev devices. Kernel module absence is tolerated. File-capability
failure is fatal.

`prerm remove` and `deconfigure` enumerate only `porta-host@*.service` instances,
stop them synchronously while the guardian and binary still exist, then disable
their boot links. The bare template is excluded. Offline removal can still remove
boot links without contacting a running manager. An upgrade does neither, keeping
the user's current stream and explicit opt-in. `postrm remove/purge/disappear`
reloads systemd/udev. User configuration, pairing keys, preferences and recovery
snapshots survive removal and purge. The package never removes or stops a
legacy host deployment.

After installation, run `porta-hostctl status --json` as the desktop user.
Hosting is enabled explicitly with `porta-hostctl enable --json`, which invokes
polkit administrator authentication. Disable it with
`porta-hostctl disable --json` and wait for desktop restore before maintenance.

The host launcher upgrades legacy filenames in an existing Porta host directory
once, using a synced private copy and an atomic directory exchange. Settings,
certificates, private keys and pairing identity survive; existing `host.conf`
wins and conflicting files are retained with distinct `.legacy-N` suffixes.
New defaults are `host.conf`, `host-state.json` and `host.log`.

## Verification without installation

```sh
python3 packaging/deb/test-maintainer-scripts.py
dpkg-deb --info /path/to/porta_VERSION_amd64.deb
dpkg-deb --contents /path/to/porta_VERSION_amd64.deb
lintian /path/to/porta_VERSION_amd64.deb
python3 packaging/deb/verify-deb.py /path/to/porta_VERSION_amd64.deb \
  --build-dir /path/to/build --output-dir /path/to/build/verification
```

The maintainer-script test rewrites only private copies to temporary paths and
mock executables; it does not call systemctl, setcap, modprobe or udevadm on the
real machine. Inspect extracted ELF dependencies with `ldd`, confirm all host
manifest paths and modes, and scan binaries/scripts for build/home paths. Never
use `dpkg -i` merely to verify a development build. Real boot, GPU, authorization,
login/relogin and restore tests belong in a later agreed deployment window.
