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

Use `git submodule update --init --recursive` from the repository root. The root
`.gitmodules` registers the prefixed paths. The unchanged manifests inside each
subtree remain for upstream history and are not used by Git in this checkout.

## Updating upstream code

All three subtrees retain full upstream history. From a clean root checkout:

```sh
git subtree pull --prefix=android https://github.com/moonlight-stream/moonlight-android.git master
git subtree pull --prefix=linux https://github.com/LizardByte/Sunshine.git master
git subtree pull --prefix=desktop https://github.com/moonlight-stream/moonlight-qt.git master
```

Resolve integration conflicts, mirror any changed subtree submodule declarations
into the root `.gitmodules` with the appropriate prefix, and preserve the fork's
Android `moonlight-common-c` URL and reviewed camera commit when merging upstream.
Then run `git submodule sync --recursive` and `git submodule update --init --recursive`,
review dependency changes, and rebuild the affected components. These commands do
not use `--squash`.

## License and attribution

Porta is based on [Moonlight Android](https://github.com/moonlight-stream/moonlight-android),
[Moonlight Qt](https://github.com/moonlight-stream/moonlight-qt), and
[Sunshine](https://github.com/LizardByte/Sunshine), under GPL-3.0.
Their original licenses and attribution remain intact in
[`android/LICENSE.txt`](android/LICENSE.txt), [`desktop/LICENSE`](desktop/LICENSE),
and [`linux/LICENSE`](linux/LICENSE).
Third-party components retain their own licenses; see [LICENSE](LICENSE).
