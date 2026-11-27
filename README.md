# Porta

Use your Android phone as a remote desktop for your Linux KDE PC, with the phone's
microphone and camera available to the host.

**Scope:** Android client + Linux (KDE Plasma) host; other platforms may come later.

- [`android/`](android/): Android client, based on Moonlight Android. See its
  [build instructions](android/README.md#building) and [fork notes](android/README.md#native-desktop-fork).
- [`linux/`](linux/): Linux host, based on Sunshine. See its
  [build instructions](linux/docs/building.md#linux) and [phone camera guide](linux/docs/phone_camera.md).

Clone with dependencies before building:

```sh
git clone --recurse-submodules https://github.com/puigjoaco/porta.git
cd porta
```

Run Android build commands from `android/`; run Linux build commands from `linux/`.
Use `git submodule update --init --recursive` from the repository root. The root
`.gitmodules` registers the prefixed paths. The unchanged manifests inside each
subtree remain for upstream history and are not used by Git in this checkout.

## Updating upstream code

Both subtrees retain full upstream history. From a clean root checkout:

```sh
git subtree pull --prefix=android https://github.com/moonlight-stream/moonlight-android.git master
git subtree pull --prefix=linux https://github.com/LizardByte/Sunshine.git master
```

Resolve integration conflicts, mirror any changed subtree submodule declarations
into the root `.gitmodules` with the appropriate prefix, and preserve the fork's
Android `moonlight-common-c` URL and reviewed camera commit when merging upstream.
Then run `git submodule sync --recursive` and `git submodule update --init --recursive`,
review dependency changes, and rebuild both components. These commands do not use
`--squash`.

## License and attribution

Porta is based on [Moonlight Android](https://github.com/moonlight-stream/moonlight-android)
and [Sunshine](https://github.com/LizardByte/Sunshine), under GPL-3.0.
Their original licenses and attribution remain intact in
[`android/LICENSE.txt`](android/LICENSE.txt) and [`linux/LICENSE`](linux/LICENSE).
Third-party components retain their own licenses; see [LICENSE](LICENSE).
