# Upstream maintenance

Porta is the single development repository for its host, desktop client, Android
client and modified native libraries. The imports retain full upstream history
without `--squash`. Work on Porta branches and send pull requests to Porta.

## Remotes

The consolidated local checkout has these upstream remotes. A fresh clone only
has `origin`; add the upstream remotes once when you need to integrate updates:

```sh
git remote add upstream-sunshine https://github.com/LizardByte/Sunshine.git
git remote add upstream-desktop https://github.com/moonlight-stream/moonlight-qt.git
git remote add upstream-android https://github.com/moonlight-stream/moonlight-android.git
git remote add upstream-common-c https://github.com/moonlight-stream/moonlight-common-c.git
git remote add upstream-libvirtualhid https://github.com/LizardByte/libvirtualhid.git
for remote in upstream-sunshine upstream-desktop upstream-android upstream-common-c upstream-libvirtualhid; do
    git remote set-url --push "$remote" DISABLED
done
```

These remotes fetch directly from the original authors. Push only Porta branches
to `origin`. `DISABLED` deliberately prevents accidental upstream pushes.

## Import revisions and layout

| Source | Porta directory | Consolidation revision |
| --- | --- | --- |
| Sunshine | `linux/` | Existing full-history subtree at Porta `33a8514da` |
| Moonlight Qt | `desktop/` | Existing full-history subtree at Porta `33a8514da` |
| Moonlight Android | `android/` | Existing full-history subtree at Porta `33a8514da` |
| Moonlight common C | `common/moonlight-common-c/` | `822ba64ce7c49c7028abd4ae7cb0739bbf38c739` |
| libvirtualhid | `linux/third-party/libvirtualhid/` | `3e5edd5868918aa7002552d03244912cd9d2b24c` |

The last two imports are byte-identical to their source commits, including
upstream manifests and nested gitlinks. Their nested submodule paths are also
registered with full prefixes in the root `.gitmodules`; Git uses that root
manifest. The old `linux/.gitmodules`, `desktop/.gitmodules` and
`android/.gitmodules` were removed to avoid conflicting declarations.

Desktop's `moonlight-common-c/moonlight-common-c` and Android's
`app/src/main/jni/moonlight-core/moonlight-common-c` are relative symlinks to the
single `common/moonlight-common-c` source. This retains the existing qmake and
NDK source/include paths and guarantees both clients use identical source.
Do not replace them with separate copies. The Linux host intentionally keeps
its original upstream common C submodule and independent pinned revision.

## Integrating upstream updates

Start from a clean worktree on an integration branch, then pull one subtree at
a time. Resolve conflicts and verify before merging the integration branch:

```sh
git subtree pull --prefix=linux upstream-sunshine master
git subtree pull --prefix=desktop upstream-desktop master
git subtree pull --prefix=android upstream-android master
git subtree pull --prefix=common/moonlight-common-c upstream-common-c master
git subtree pull --prefix=linux/third-party/libvirtualhid upstream-libvirtualhid master
```

Upstream host/client imports can reintroduce component `.gitmodules` files,
the original client common C gitlinks, or the host libvirtualhid gitlink.
Resolve those conflicts in favor of Porta's vendored directories and client
symlinks. Incorporate new dependency declarations into the root `.gitmodules`
with their full Porta paths, then remove component-level manifests again.
Preserve the microphone/camera protocol additions and libvirtualhid fixes when
merging library updates. Update the shared client library only once, through
its own subtree; never restore either client's independent submodule.

```sh
git submodule sync --recursive
git submodule update --init --recursive
```

Review gitlink and URL changes, build both clients and the Debian package, and
run the package verifier and desktop tests. These imports are deliberately not
squashed; do not squash future subtree pulls. Any upstream contribution can be
prepared separately from Porta without making another personal fork a build
or maintenance dependency.
