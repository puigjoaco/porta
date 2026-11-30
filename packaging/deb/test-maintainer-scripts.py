#!/usr/bin/env python3
"""Exercise script commands using private path rewrites and mock executables.

Never execute the unmodified maintainer scripts outside dpkg. No privileged
commands, live service operations or real file-capability changes occur here.
"""
import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent


def main():
    with tempfile.TemporaryDirectory(prefix='porta-maintainer-') as temporary:
        root = Path(temporary)
        commands = root / 'commands'
        commands.mkdir()
        (root / 'run/systemd/system').mkdir(parents=True)
        (root / 'run/udev').mkdir(parents=True)
        log = root / 'commands.log'
        mock = '''#!/bin/sh
name=${0##*/}
printf '%s' "$name" >> "$PORTA_TEST_LOG"
printf ' <%s>' "$@" >> "$PORTA_TEST_LOG"
printf '\\n' >> "$PORTA_TEST_LOG"
case "$name:$1" in
  systemctl:list-units)
    echo 'porta-host@active.service loaded active running Host'
    echo 'porta-host@disabled.service loaded inactive dead Host'
    ;;
  systemctl:list-unit-files)
    echo 'porta-host@.service disabled enabled'
    echo 'porta-host@active.service enabled disabled'
    echo 'porta-host@offline.service enabled disabled'
    echo 'unrelated.service enabled enabled'
    ;;
  setcap:*) exit "${PORTA_TEST_CAP_FAILURE:-0}" ;;
  systemctl:stop) exit "${PORTA_TEST_STOP_FAILURE:-0}" ;;
  modprobe:*) exit 1 ;; # missing kernel modules are explicitly tolerated
esac
exit 0
'''
        for name in ('systemctl', 'setcap', 'modprobe', 'udevadm'):
            path = commands / name
            path.write_text(mock)
            path.chmod(0o755)
        scripts = {}
        for name in ('postinst', 'prerm', 'postrm'):
            original = HERE / 'debian' / name
            content = original.read_text()
            assert 'v4l2loopback' not in content and 'rmmod' not in content
            assert 'modprobe -r' not in content and 'modprobe --remove' not in content
            subprocess.run(['sh', '-n', str(original)], check=True)
            script = original.read_text().replace(
                'PATH=/usr/sbin:/usr/bin:/sbin:/bin', f'PATH={commands}:/usr/bin:/bin')
            script = script.replace('/run/systemd/system', str(root / 'run/systemd/system'))
            script = script.replace('/run/udev', str(root / 'run/udev'))
            script = script.replace('/usr/bin/porta-host', str(root / 'usr/bin/porta-host'))
            scripts[name] = root / name
            scripts[name].write_text(script)

        def invoke(name, argument, expected=0, **extra):
            log.write_text('')
            result = subprocess.run(['sh', str(scripts[name]), argument],
                                    env=dict(os.environ, PORTA_TEST_LOG=str(log), **extra))
            assert result.returncode == expected, (name, argument, result.returncode)
            return log.read_text().splitlines()

        for mode in ('configure',):
            lines = invoke('postinst', mode)
            assert len(lines) == 9, lines
            assert lines[0].startswith('setcap <cap_sys_admin,cap_sys_nice+p>'), lines
            assert 'systemctl <daemon-reload>' in lines
            assert not any(word in '\n'.join(lines) for word in ('<start>', '<restart>', '<enable>', '<preset>'))
            probes = [line for line in lines if line.startswith('modprobe ')]
            assert probes == ['modprobe <uinput>', 'modprobe <uhid>'], probes
        invoke('postinst', 'configure', expected=7, PORTA_TEST_CAP_FAILURE='7')
        assert invoke('postinst', 'abort-upgrade') == []
        assert invoke('prerm', 'upgrade') == []
        assert invoke('prerm', 'failed-upgrade') == []
        lines = invoke('prerm', 'remove')
        for unit in ('active', 'disabled', 'offline'):
            stop = f'systemctl <stop> <porta-host@{unit}.service>'
            disable = f'systemctl <--no-reload> <disable> <porta-host@{unit}.service>'
            assert stop in lines and disable in lines, lines
            assert lines.index(stop) < lines.index(disable), lines
        assert not any('<porta-host@.service>' in line or '<unrelated.service>' in line for line in lines)
        lines = invoke('prerm', 'remove', expected=9, PORTA_TEST_STOP_FAILURE='9')
        assert not any('<disable>' in line for line in lines), lines
        for argument in ('remove', 'purge', 'disappear'):
            assert invoke('postrm', argument) == [
                'systemctl <daemon-reload>', 'udevadm <control> <--reload-rules>']
        assert invoke('postrm', 'upgrade') == []
        # Offline/chroot configure still applies caps; no real systemd/udev call.
        (root / 'run/systemd/system').rmdir()
        (root / 'run/udev').rmdir()
        lines = invoke('postinst', 'configure')
        assert len(lines) == 3 and not any('systemctl' in line or 'udevadm' in line for line in lines)
        lines = invoke('prerm', 'remove')
        assert not any('<stop>' in line or 'list-units' in line for line in lines), lines
        assert 'systemctl <--no-reload> <disable> <porta-host@offline.service>' in lines
    print('PASS: maintainer script syntax, configure/failure/upgrade/remove/purge/offline simulations')


if __name__ == '__main__':
    main()
