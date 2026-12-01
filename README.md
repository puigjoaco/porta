# Porta

Connect to your Linux KDE PC from an Android phone or Linux desktop. The Android
client also makes the phone's microphone and camera available to the host.

**Scope:** Android client + Linux desktop client + Linux (KDE Plasma) host.

- [`android/`](android/): Android client, based on Moonlight Android. See its
  [build instructions](android/README.md#building) and [fork notes](android/README.md#native-desktop-fork).
- [`desktop/`](desktop/): Linux desktop client, based on Moonlight Qt. See its
  [client documentation](desktop/README.md) and the build command below.
- [`linux/`](linux/): Linux host, based on Sunshine. See its
  [build instructions](linux/docs/building.md#linux) and [phone camera guide](linux/docs/phone_camera.md).

Clone with dependencies before building:

```sh
git clone --recurse-submodules https://github.com/puigjoaco/porta.git
cd porta
```

Run Android build commands from `android/` and Linux host build commands from
`linux/`. Build the Linux desktop client out of tree with Qt 6, SDL2/SDL2_ttf,
FFmpeg, OpenSSL, Opus, VAAPI, EGL, DRM, and Wayland development packages:

```sh
cd desktop
mkdir -p ../build-desktop
cd ../build-desktop
qmake6 ../desktop/moonlight-qt.pro CONFIG+=release CONFIG+=disable-libplacebo
make -j8
# Result: app/porta
```

Build the single Debian package (desktop client and optional Linux host) from
this checkout with `packaging/deb/build-deb.sh`. See
[packaging/deb/README.md](packaging/deb/README.md) for prerequisites, toolchain
locations and verification. It does not require another Porta checkout.

The clients share one source tree at [`common/moonlight-common-c`](common/moonlight-common-c).
Their original native build paths are relative symlinks to that directory, so
Android and desktop always compile the same protocol implementation. Linux
supports these symlinks directly. The host keeps its separate upstream protocol
revision for compatibility.

Use `git submodule update --init --recursive` from the repository root.
The root `.gitmodules` is the only active manifest, including dependencies
inside imported source trees. Remaining submodules belong to upstream authors;
Porta's own host, clients and modified libraries are all stored here with history.
All Porta development and pull requests belong in this repository.

## Updating upstream code

See [docs/UPSTREAM.md](docs/UPSTREAM.md) for the upstream remotes, import revisions,
`git subtree pull` commands and conflict handling. No personal fork is needed.

## License and attribution

Porta is based on [Moonlight Android](https://github.com/moonlight-stream/moonlight-android),
[Moonlight Qt](https://github.com/moonlight-stream/moonlight-qt), and
[Sunshine](https://github.com/LizardByte/Sunshine), under GPL-3.0.
Their original licenses and attribution remain intact in
[`android/LICENSE.txt`](android/LICENSE.txt), [`desktop/LICENSE`](desktop/LICENSE),
and [`linux/LICENSE`](linux/LICENSE).
Third-party components retain their own licenses; see [LICENSE](LICENSE).
