#!/usr/bin/env python3
"""Inspect an already built package in scratch space, without installing it."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile


SUNSHINE_ICON = '/usr/share/icons/hicolor/scalable/apps/dev.lizardbyte.app.Sunshine.svg'


def output(*args):
    return subprocess.check_output(list(map(str, args)), text=True, stderr=subprocess.STDOUT)


def reference_target(path):
    """Map only intentionally retired fixed branding paths to their shipped replacements."""
    if path in ('/usr/share/porta/host/sunshine-kwin-output',
                '/usr/libexec/porta/sunshine-kwin-output'):
        return path.replace('sunshine-kwin-output', 'porta-kwin-output')
    if path == '/usr/share/porta/host/web/sunshine-esm-stats.json':
        return '/usr/share/porta/host/web/porta-esm-stats.json'
    if re.fullmatch(r'/usr/share/porta/host/web/images/(?:logo-sunshine(?:-(?:16|45))?|sunshine(?:-(?:locked|pausing|playing)(?:-(?:16|45))?)?)\.(?:png|svg|ico)', path):
        return '/usr/share/porta/host/web/images/porta.png'
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('package', type=Path)
    parser.add_argument('--output-dir', type=Path, required=True)
    parser.add_argument('--build-dir', type=Path, required=True)
    parser.add_argument('--reference-manifest', type=Path)
    args = parser.parse_args()
    package = args.package.resolve()
    destination = args.output_dir.resolve()
    if destination == package.parent or destination in package.parents:
        raise RuntimeError('Verification output must not contain the package')
    destination.mkdir(parents=True, exist_ok=True)
    extracted = destination / 'extracted'
    if extracted.exists():
        shutil.rmtree(extracted)
    extracted.mkdir()
    info = output('dpkg-deb', '--info', package)
    (destination / 'package-info.txt').write_text(info)
    listing = output('dpkg-deb', '--contents', package)
    (destination / 'package-contents.txt').write_text(listing)
    payload = subprocess.check_output(['dpkg-deb', '--fsys-tarfile', str(package)])
    with tarfile.open(fileobj=io.BytesIO(payload)) as archive:
        members = archive.getmembers()
        for member in members:
            assert member.uid == member.gid == 0, member.name
            if not member.issym():
                assert not member.mode & 0o7022, (member.name, oct(member.mode))
            assert member.isdir() or member.isfile() or member.issym(), member.name
    output('dpkg-deb', '--extract', package, extracted)
    control = destination / 'control'
    output('dpkg-deb', '--control', package, control)
    for script in ('postinst', 'prerm', 'postrm'):
        output('sh', '-n', control / script)
        assert (control / script).read_bytes() == (Path(__file__).parent / 'debian' / script).read_bytes()
    for line in (control / 'md5sums').read_text().splitlines():
        digest, path = line.split('  ', 1)
        assert hashlib.md5((extracted / path).read_bytes()).hexdigest() == digest, path
    assert output('dpkg-deb', '-f', package, 'Package').strip() == 'porta'
    assert output('dpkg-deb', '-f', package, 'Architecture').strip() == 'amd64'
    depends = output('dpkg-deb', '-f', package, 'Depends').strip()
    assert not re.search(r'nvidia|cuda|nvenc', depends, re.I), depends
    # The camera fails softly without the module, so a kernel flavor without the
    # generic module package must not block installation.
    for dependency in ('ffmpeg', 'xdg-desktop-portal', 'xdg-desktop-portal-kde'):
        assert dependency in depends, (dependency, depends)
    assert output('dpkg-deb', '-f', package, 'Recommends').strip() == ('scrcpy (>= 3.3), intel-media-va-driver-non-free, '
                                                                  'linux-modules-v4l2loopback-generic | v4l2loopback-dkms (>= 0.15.3)')
    assert output('dpkg-deb', '-f', package, 'Suggests').strip() == 'adb'
    desktops = list(extracted.glob('usr/share/applications/*.desktop'))
    assert [p.name for p in desktops] == ['app.porta.desktop'], desktops
    assert not (extracted / 'etc').exists()
    # Camera provisioning belongs to authorized runtime startup, not dpkg or boot.
    assert not list(extracted.glob('**/modprobe.d/*'))
    for path in extracted.glob('**/modules-load.d/*'):
        assert 'v4l2loopback' not in path.read_text(), path
    for script in ('postinst', 'prerm', 'postrm'):
        text = (control / script).read_text()
        assert 'v4l2loopback' not in text and 'rmmod' not in text
        assert not re.search(r'modprobe\s+(?:-r|--remove)', text)
        assert not re.search(r'systemctl\s+(?:--\S+\s+)*(?:enable|preset|start|restart)\b', text)
    assert not list(extracted.rglob('*.pyc'))
    manifest = args.build_dir / 'cmake-build-host/install_manifest.txt'
    installed = manifest.read_text().splitlines()
    for path in installed:
        if path == SUNSHINE_ICON:
            assert not (extracted / path.lstrip('/')).exists(), path
            continue
        assert (extracted / path.lstrip('/')).is_file(), path
    for path in ('usr/bin/porta', 'usr/bin/porta-host', 'usr/bin/porta-hostctl',
                 'usr/libexec/porta/porta-host-launch', 'usr/libexec/porta/porta-host-admin',
                 'usr/libexec/porta/porta-host-runtime',
                 'usr/share/porta/host/porta-kwin-output',
                 'usr/libexec/porta/porta-kwin-output'):
        assert (extracted / path).stat().st_mode & 0o777 == 0o755, path
    for path in ('usr/libexec/porta/porta_host.py', 'usr/libexec/porta/porta_hostctl.py',
                 'usr/libexec/porta/porta_camera.py',
                 'usr/libexec/porta/porta_paths.py', 'usr/lib/systemd/system/porta-host@.service',
                 'usr/share/polkit-1/actions/org.porta.host.policy'):
        assert (extracted / path).stat().st_mode & 0o777 == 0o644, path
    # Legal notices retain required upstream attribution; ordinary web assets do not.
    web = extracted / 'usr/share/porta/host/web'
    for item in web.rglob('*'):
        assert not re.search(r'sunshine|moonlight', item.name, re.I), item
    for locale in (web / 'assets/locale').glob('*.json'):
        def check_values(value):
            """Keep compatibility keys while rejecting upstream brands in visible locale values."""
            if isinstance(value, dict):
                for child in value.values():
                    check_values(child)
            elif isinstance(value, str):
                assert not re.search(r'sunshine|moonlight', value, re.I), locale
        check_values(json.loads(locale.read_text()))
    reference_missing = []
    if args.reference_manifest:
        reference_missing = [p for p in args.reference_manifest.read_text().splitlines()
                             if p != SUNSHINE_ICON and not (extracted / reference_target(p).lstrip('/')).is_file()]
        # Reused historical build directories contained obsolete hashed bundles.
        # Renamed fixed assets above must resolve to their Porta replacements.
        # Everything else in the reference is a required fixed package path.
        assert all(re.match(r'/usr/share/porta/host/web/assets/[^/]+-[\w-]+\.(js|css)$', p)
                   for p in reference_missing), reference_missing
    path_matches = []
    elf_names = []
    for item in extracted.rglob('*'):
        if not item.is_file():
            continue
        contents = item.read_bytes()
        elf = contents.startswith(b'\x7fELF')
        script = contents.startswith(b'#!') or item.suffix == '.py'
        if elf or script:
            if b'/home/' in contents or os.fsencode(args.build_dir.resolve()) in contents:
                path_matches.append(str(item.relative_to(extracted)))
        if elf:
            elf_names.append(str(item.relative_to(extracted)))
            ldd = output('ldd', item)
            (destination / (item.name + '-ldd.txt')).write_text(ldd)
            assert 'not found' not in ldd, ldd
            paths = re.findall(r'(?:=>\s+|^\s*)(/[^\s]+)', ldd, re.M)
            assert all(p.startswith(('/lib/', '/lib64/', '/usr/lib/')) for p in paths), ldd
            dynamic = output('readelf', '-d', item)
            (destination / (item.name + '-dynamic.txt')).write_text(dynamic)
            assert not re.search(r'\(NEEDED\).*?(cuda|nvidia|nvenc)', dynamic, re.I), dynamic
            assert not re.search(r'\((?:RPATH|RUNPATH)\)', dynamic), dynamic
    assert not path_matches, path_matches
    lintian = None
    if shutil.which('lintian'):
        lint = subprocess.run(['lintian', str(package)], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True)
        lintian = lint.stdout
        (destination / 'lintian.txt').write_text(lintian)
        assert not re.search(r'^E:', lintian, re.M), lintian
    summary = {'package': package.name, 'sha256': hashlib.sha256(package.read_bytes()).hexdigest(),
               'bytes': package.stat().st_size, 'payload_files': sum(m.isfile() for m in members),
               'host_manifest_files': len(installed), 'elf_files': elf_names, 'depends': depends,
               'reference_obsolete_web_bundles': reference_missing,
               'path_leaks': path_matches, 'lintian': lintian}
    (destination / 'verification.json').write_text(json.dumps(summary, indent=2) + '\n')
    print(json.dumps(summary, indent=2))


if __name__ == '__main__':
    main()
