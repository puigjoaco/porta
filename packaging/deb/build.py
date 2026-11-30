#!/usr/bin/env python3
"""Build the single Porta Debian binary package without root or live installs."""
import argparse
import configparser
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile

SUNSHINE_ICON = '/usr/share/icons/hicolor/scalable/apps/dev.lizardbyte.app.Sunshine.svg'


HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
REQUIRED_HOST_MODULES = {
    'third-party/build-deps', 'third-party/glad', 'third-party/libdisplaydevice',
    'third-party/lizardbyte-common', 'third-party/moonlight-common-c', 'third-party/libvirtualhid',
    'third-party/plasma-wayland-protocols', 'third-party/Simple-Web-Server',
    'third-party/wayland-protocols', 'third-party/wlr-protocols',
}


def run(*args, cwd=None, capture=False, env=None):
    print('+', ' '.join(map(str, args)), flush=True)
    result = subprocess.run(list(map(str, args)), cwd=cwd, env=env, check=True,
                            text=True, stdout=subprocess.PIPE if capture else None)
    return result.stdout.strip() if capture else ''


def git(directory, *args):
    return run('git', '-C', directory, *args, capture=True)


def populate_modules(source, tree_repo, treeish, prefix='', reference=None, records=None):
    """Honor subtree gitlinks, even though their .gitmodules live below repo root."""
    config = configparser.ConfigParser(interpolation=None)
    config.read(source / '.gitmodules')
    for section in config.sections():
        relative = config[section]['path']
        if prefix == 'linux' and relative not in REQUIRED_HOST_MODULES:
            continue
        if prefix.endswith('/build-deps') and relative.rsplit('/', 1)[-1] in {
                'AMF', 'Vulkan-Headers', 'Vulkan-Loader'}:
            continue  # Windows AMF and disabled Vulkan are not part of this build.
        entry = git(tree_repo, 'ls-tree', treeish, '--', relative)
        if not entry.startswith('160000 '):
            raise RuntimeError(f'Missing pinned gitlink: {prefix}/{relative}')
        sha = entry.split()[2]
        target = source / relative
        url = config[section]['url']
        local = reference / relative if reference else None
        if not (target / '.git').exists():
            if target.exists():
                target.rmdir()  # git archive creates empty gitlink directories
            if local and (local / '.git').exists():
                has_sha = subprocess.run(['git', '-C', str(local), 'cat-file', '-e', sha],
                                         stderr=subprocess.DEVNULL).returncode == 0
            else:
                has_sha = False
            if has_sha:
                run('git', 'clone', '--shared', '--no-checkout', local, target)
                run('git', '-C', target, 'remote', 'set-url', 'origin', url)
            else:
                run('git', 'init', target)
                run('git', '-C', target, 'remote', 'add', 'origin', url)
                run('git', '-C', target, 'fetch', '--depth=1', 'origin', sha)
            run('git', '-C', target, 'checkout', '--detach', sha)
        if git(target, 'rev-parse', 'HEAD') != sha:
            raise RuntimeError(f'Dependency cache has unexpected revision: {target}')
        records.append({'path': f'{prefix}/{relative}', 'url': url, 'revision': sha})
        if (target / '.gitmodules').exists():
            populate_modules(target, target, 'HEAD', f'{prefix}/{relative}', local, records)


def copy_file(source, target, executable=False):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
    target.chmod(0o755 if executable else 0o644)


def notices(source, target):
    """Keep full upstream license texts, including licenses embedded by npm."""
    names = re.compile(r'^(licen[cs]e|copying|copyright|notice|authors|patents)([._-].*)?$', re.I)
    for root, dirs, files in os.walk(source):
        dirs[:] = [d for d in dirs if d != '.git']
        for name in files:
            if names.match(name) and Path(name).suffix not in ('.c', '.cpp', '.h', '.py'):
                item = Path(root) / name
                if item.is_file():
                    copy_file(item, target / item.relative_to(source))


def compressed(path, contents):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open('wb') as raw:
        with gzip.GzipFile(fileobj=raw, mode='wb', mtime=0) as zipped:
            zipped.write(contents.encode())


def system_notice(library, target):
    """Retain distribution notices for code linked from installed static archives."""
    owner = run('dpkg-query', '--search', library, capture=True).split(': ', 1)[0].split(':', 1)[0]
    notice = Path('/usr/share/doc') / owner / 'copyright'
    if not notice.is_file():
        raise RuntimeError(f'Missing copyright notice for static dependency: {library}')
    copy_file(notice, target / owner / 'copyright')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path,
                        default=Path.home() / '.cache/agent-scratch/porta/deb-build')
    parser.add_argument('--jobs', type=int, default=6)
    parser.add_argument('--host-reference', type=Path,
                        help='Optional initialized host checkout used only as a read-only dependency cache')
    parser.add_argument('--client-reference', type=Path,
                        help='Optional initialized client checkout used only as a read-only dependency cache')
    parser.add_argument('--ffmpeg-bundle', type=Path,
                        help='Optional prepared FFmpeg bundle matching the pinned build-deps release')
    parser.add_argument('--cuda-compiler', type=Path,
                        default=Path(shutil.which('nvcc') or '/usr/local/cuda/bin/nvcc'))
    parser.add_argument('--npm', type=Path, default=Path(shutil.which('npm') or '/usr/bin/npm'))
    parser.add_argument('--nasm', type=Path, default=Path(shutil.which('nasm') or '/usr/bin/nasm'))
    args = parser.parse_args()
    build = args.build_dir.expanduser().resolve()
    if build == REPO or REPO in build.parents or build in REPO.parents:
        raise RuntimeError('Build directory must be outside the repository and its ancestors')
    if args.jobs < 1:
        raise RuntimeError('--jobs must be positive')
    if run('dpkg', '--print-architecture', capture=True) != 'amd64':
        raise RuntimeError('This package currently targets amd64')
    for command in ('cmake', 'ninja', 'qmake6', 'make', 'git', 'dpkg-shlibdeps', 'dpkg-deb', 'strip'):
        if not shutil.which(command):
            raise RuntimeError(f'Missing build dependency: {command}')
    for tool in (args.cuda_compiler, args.npm, args.nasm):
        if not tool.is_file() or not os.access(tool, os.X_OK):
            raise RuntimeError(f'Missing build tool; specify its explicit command-line path: {tool}')
    run(args.npm, '--version', capture=True)
    run(args.nasm, '--version', capture=True)
    sha = git(REPO, 'rev-parse', 'HEAD')
    epoch = int(git(REPO, 'show', '-s', '--format=%ct', 'HEAD'))
    date = run('date', '-u', f'--date=@{epoch}', '+%Y%m%d', capture=True)
    # The commit count keeps versions ordered; a hash alone can sort backwards.
    count = git(REPO, 'rev-list', '--count', 'HEAD')
    version = f'0.1.0~git{date}.{count}.g{sha[:9]}'
    os.environ['SOURCE_DATE_EPOCH'] = str(epoch)
    build.mkdir(parents=True, exist_ok=True)
    # Prevent two builders from changing a shared stage/configuration at once.
    import fcntl
    lock = (build / '.build.lock').open('w')
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    source = build / 'source'
    identity = build / 'source-revision'
    if source.exists() and (not identity.exists() or identity.read_text().strip() != sha):
        raise RuntimeError('Source revision changed; select a new --build-dir')
    if not source.exists():
        source.mkdir()
        archive = build / 'source.tar'
        run('git', '-C', REPO, 'archive', '--format=tar', f'--output={archive}', 'HEAD', 'linux', 'desktop')
        with tarfile.open(archive) as tar:
            tar.extractall(source, filter='tar')
        archive.unlink()
        identity.write_text(sha + '\n')
    records = [{'path': '.', 'url': 'https://github.com/puigjoaco/porta', 'revision': sha}]
    for component, reference in [('linux', args.host_reference), ('desktop', args.client_reference)]:
        populate_modules(source / component, REPO, f'{sha}:{component}', component,
                         reference.resolve() if reference else None, records)
    (build / 'build-inputs.json').write_text(json.dumps(records, indent=2) + '\n')
    host = build / 'cmake-build-host'
    client = build / 'client'
    stage = build / 'stage'
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir()
    stage.chmod(0o755)
    host.mkdir(exist_ok=True)
    client.mkdir(exist_ok=True)
    ffmpeg = host / '_deps/ffmpeg'
    if args.ffmpeg_bundle:
        ffmpeg = build / 'prepared-ffmpeg'
        if not ffmpeg.exists():
            shutil.copytree(args.ffmpeg_bundle.resolve(), ffmpeg)
    elif (build / 'prepared-ffmpeg').exists():
        ffmpeg = build / 'prepared-ffmpeg'
    # Map both __FILE__ and debug paths; never embed the builder's home directory.
    maps = f'-ffile-prefix-map={build}=/usr/src/porta -fdebug-prefix-map={build}=/usr/src/porta'
    cflags = run('dpkg-buildflags', '--get', 'CFLAGS', capture=True) + ' ' + maps
    cxxflags = run('dpkg-buildflags', '--get', 'CXXFLAGS', capture=True) + ' ' + maps
    cppflags = run('dpkg-buildflags', '--get', 'CPPFLAGS', capture=True)
    ldflags = run('dpkg-buildflags', '--get', 'LDFLAGS', capture=True)
    env = dict(os.environ, BRANCH='porta', BUILD_VERSION='0.1.0', COMMIT=sha,
               CLONE_URL='https://github.com/puigjoaco/porta', CFLAGS=cflags,
               CXXFLAGS=cxxflags, LDFLAGS=ldflags)
    cmake = ['cmake', '-S', source / 'linux', '-B', host, '-G', 'Ninja',
             '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_INSTALL_PREFIX=/usr',
             '-DCMAKE_INSTALL_LIBEXECDIR=libexec', '-DSUNSHINE_ASSETS_DIR=share/porta/host',
             '-DSUNSHINE_BUILD_PORTA=ON', '-DSUNSHINE_ENABLE_TRAY=OFF',
             '-DSUNSHINE_ENABLE_CUDA=ON', '-DCUDA_FAIL_ON_MISSING=ON',
             f'-DCMAKE_CUDA_COMPILER={args.cuda_compiler.resolve()}',
             '-DCMAKE_CUDA_RUNTIME_LIBRARY=Static', '-DSUNSHINE_ENABLE_VAAPI=ON',
             '-DSUNSHINE_ENABLE_VULKAN=OFF', '-DSUNSHINE_ENABLE_KWIN=ON',
             '-DSUNSHINE_ENABLE_DRM=ON', '-DSUNSHINE_ENABLE_X11=ON',
             '-DSUNSHINE_ENABLE_WAYLAND=ON', '-DSUNSHINE_ENABLE_PORTAL=ON',
             '-DBUILD_TESTS=OFF', '-DBUILD_DOCS=OFF', f'-DNPM={args.npm.resolve()}',
             f'-DCMAKE_C_FLAGS={cflags} {cppflags}',
             f'-DCMAKE_CXX_FLAGS={cxxflags} {cppflags}',
             f'-DCMAKE_EXE_LINKER_FLAGS={ldflags}',
             '-DSUNSHINE_PUBLISHER_NAME=Porta contributors',
             '-DSUNSHINE_PUBLISHER_ISSUE_URL=https://github.com/puigjoaco/porta/issues']
    if ffmpeg == build / 'prepared-ffmpeg':
        cmake.append(f'-DFFMPEG_PREPARED_BINARIES={ffmpeg}')
    run(*cmake, env=env)
    # Rebuild the pinned SVT source: the upstream archive embeds CI home paths
    # in assertion strings. Do not rewrite strings in a compiled ELF.
    svt = build / 'cmake-build-svt'
    run('cmake', '-S', source / 'linux/third-party/build-deps/third-party/FFmpeg/SVT-AV1',
        '-B', svt, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_SHARED_LIBS=OFF',
        '-DBUILD_APPS=OFF', '-DBUILD_DEC=OFF', '-DBUILD_TESTING=OFF', '-DENABLE_AVX512=ON',
        '-DSVT_AV1_LTO=OFF', f'-DCMAKE_OUTPUT_DIRECTORY={svt / "lib"}',
        f'-DCMAKE_ASM_NASM_COMPILER={args.nasm.resolve()}',
        f'-DCMAKE_C_FLAGS={cflags} {cppflags}', f'-DCMAKE_CXX_FLAGS={cxxflags} {cppflags}', env=env)
    run('cmake', '--build', svt, '--target', 'SvtAv1Enc', '--parallel', args.jobs, env=env)
    rebuilt_svt = svt / 'lib/libSvtAv1Enc.a'
    bundled_svt = ffmpeg / 'lib/libSvtAv1Enc.a'
    if hashlib.sha256(rebuilt_svt.read_bytes()).digest() != hashlib.sha256(bundled_svt.read_bytes()).digest():
        copy_file(rebuilt_svt, bundled_svt)
    run('cmake', '--build', host, '--parallel', args.jobs, env=env)
    run('cmake', '--install', host, env=dict(env, DESTDIR=str(stage)))
    # Only the disabled tray and the omitted Sunshine launchers use this icon,
    # and shipping it conflicts with an installed upstream sunshine package.
    (stage / SUNSHINE_ICON.lstrip('/')).unlink()
    # Preserve the asset lookup path, with architecture-dependent code in
    # libexec rather than usr/share (Debian Policy 10.2).
    helper = stage / 'usr/share/porta/host/sunshine-kwin-output'
    helper_target = stage / 'usr/libexec/porta/sunshine-kwin-output'
    helper.rename(helper_target)
    helper.symlink_to('../../../libexec/porta/sunshine-kwin-output')
    for module in (stage / 'usr/libexec/porta').glob('*.py'):
        contents = module.read_text()
        if contents.startswith('#!'):
            module.write_text(contents.split('\n', 1)[1])
    run('qmake6', source / 'desktop/moonlight-qt.pro', 'CONFIG+=release',
        'CONFIG+=disable-libplacebo', 'PREFIX=/usr', cwd=client, env=env)
    run('make', f'-j{args.jobs}', 'release', cwd=client, env=env)
    run('make', 'install', f'INSTALL_ROOT={stage}', cwd=client, env=env)
    doc = stage / 'usr/share/doc/porta'
    doc.mkdir(parents=True)
    copy_file(HERE / 'debian/copyright', doc / 'copyright')
    for component in ('linux', 'desktop'):
        notices(source / component, doc / 'third-party-notices' / component)
    # CMake-fetched dependencies also contribute statically linked code.
    notices(host / '_deps', doc / 'third-party-notices/build-dependencies')
    toolkit = args.cuda_compiler.resolve().parent.parent
    # NVIDIA's toolkit layout, its lib64 variant, or Ubuntu's nvidia-cuda-toolkit.
    cudart = next((candidate for candidate in (
        toolkit / 'targets/x86_64-linux/lib/libcudart_static.a',
        toolkit / 'lib64/libcudart_static.a',
        Path('/usr/lib/x86_64-linux-gnu/libcudart_static.a')) if candidate.is_file()), None)
    if cudart is None:
        raise RuntimeError(f'libcudart_static.a not found for CUDA compiler {args.cuda_compiler}')
    for library in (cudart,
                    Path('/usr/lib/x86_64-linux-gnu/libopus.a'),
                    Path(run('gcc', '-print-libgcc-file-name', capture=True))):
        system_notice(library, doc / 'third-party-notices/system-static-libraries')
    # Include bundle hashes without recording local cache/home paths.
    records.append({'path': 'prepared-ffmpeg', 'archives': {
        p.name: hashlib.sha256(p.read_bytes()).hexdigest()
        for p in sorted((ffmpeg / 'lib').glob('*.a'))}})
    (build / 'build-inputs.json').write_text(json.dumps(records, indent=2) + '\n')
    copy_file(HERE / 'README.md', doc / 'README.Debian')
    for manual in (HERE / 'debian').glob('*.1'):
        compressed(stage / 'usr/share/man/man1' / (manual.name + '.gz'), manual.read_text())
    copy_file(HERE / 'debian/lintian-overrides', stage / 'usr/share/lintian/overrides/porta')
    compressed(doc / 'build-inputs.json.gz', (build / 'build-inputs.json').read_text())
    compressed(doc / 'changelog.gz',
               f'porta ({version}) unstable; urgency=medium\n\n'
               '  * Combine the Porta desktop client and opt-in Plasma host.\n\n'
               ' -- Porta contributors <porta@users.noreply.github.com>  ' +
               run('date', '-u', f'--date=@{epoch}', '-R', capture=True) + '\n')
    for name in ('porta', 'porta-host'):
        run('strip', '--strip-unneeded', stage / 'usr/bin' / name)
    run('strip', '--strip-unneeded', stage / 'usr/share/porta/host/sunshine-kwin-output')
    # dpkg-shlibdeps needs a source-style debian/control, only in scratch space.
    debian = build / 'debian'
    debian.mkdir(exist_ok=True)
    (debian / 'control').write_text('Source: porta\nSection: net\nPriority: optional\n'
                                  'Maintainer: Porta contributors <porta@users.noreply.github.com>\n\n'
                                  'Package: porta\nArchitecture: amd64\nDescription: Porta\n')
    shared = run('dpkg-shlibdeps', '-O', '-e' + str(stage / 'usr/bin/porta'),
                 '-e' + str(stage / 'usr/bin/porta-host'),
                 '-e' + str(stage / 'usr/share/porta/host/sunshine-kwin-output'),
                 cwd=build, capture=True).removeprefix('shlibs:Depends=')
    if re.search(r'cuda|nvidia|nvenc', shared, re.I):
        raise RuntimeError(f'Unexpected mandatory NVIDIA dependency: {shared}')
    runtime = ('libcap2-bin, libavahi-client3, libavahi-common3, avahi-daemon, '
               'python3, python3-dbus, python3-gi, gir1.2-glib-2.0, '
               'polkitd, pkexec, systemd, udev, kmod, plasma-workspace (>= 6), '
               'libkscreen-bin, qdbus-qt6, libkf6config-bin, pipewire, pipewire-pulse, '
               'wireplumber, qt6-wayland, hicolor-icon-theme, ffmpeg, '
               'xdg-desktop-portal, xdg-desktop-portal-kde, '
               'qml6-module-qtcore, qml6-module-qtqml-workerscript, '
               'qml6-module-qtquick, qml6-module-qtquick-controls, '
               'qml6-module-qtquick-layouts, qml6-module-qtquick-window, '
               'qml6-module-qtquick-shapes, qml6-module-qtquick-effects')
    control = stage / 'DEBIAN'
    control.mkdir()
    metadata = (HERE / 'debian/control.in').read_text()
    installed_size = sum(p.stat().st_size for p in stage.rglob('*') if p.is_file()) // 1024 + 1
    metadata = metadata.replace('@VERSION@', version).replace('@SIZE@', str(installed_size))
    (control / 'control').write_text(metadata.replace('@DEPENDS@', shared + ', ' + runtime))
    for script in ('postinst', 'prerm', 'postrm'):
        copy_file(HERE / 'debian' / script, control / script, executable=True)
        run('sh', '-n', control / script)
    sums = []
    for item in sorted(stage.rglob('*')):
        if item.is_file() and not item.is_symlink() and control not in item.parents:
            sums.append(hashlib.md5(item.read_bytes()).hexdigest() + '  ' + str(item.relative_to(stage)))
    (control / 'md5sums').write_text('\n'.join(sums) + '\n')
    for item in stage.rglob('*'):
        if not item.is_symlink():
            item.chmod(0o755 if item.is_dir() or item.stat().st_mode & 0o111 else 0o644)
        os.utime(item, (epoch, epoch), follow_symlinks=False)
    artifact = build / f'porta_{version}_amd64.deb'
    temporary_artifact = artifact.with_suffix('.deb.partial')
    run('dpkg-deb', '--root-owner-group', '--build', stage, temporary_artifact)
    temporary_artifact.replace(artifact)
    print(f'Package ready: {artifact}', flush=True)


if __name__ == '__main__':
    main()
