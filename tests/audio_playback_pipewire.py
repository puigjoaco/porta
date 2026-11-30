#!/usr/bin/env python3
"""Measure playback only in private PipeWire/Pulse daemons, with no hardware.

python3 tests/audio_playback_pipewire.py /abs/probe_before /abs/probe_after [steady|jitter]
Use --driver pipewire for native SDL PipeWire playback.
The probes must be built from audio_playback_probe.cpp. Each run writes JSON and
server logs below ~/.cache/agent-scratch/porta/playback-latency/.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def run(before, after, scenario, selected, driver):
    scratch = Path.home() / '.cache/agent-scratch/porta/playback-latency'
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='pa-', dir=scratch.parent) as temporary:
        root = Path(temporary)
        for path in ['runtime', 'config/wireplumber/wireplumber.conf.d', 'state', 'cache', 'data']:
            (root / path).mkdir(parents=True, exist_ok=True)
        (root / 'runtime').chmod(0o700)
        (root / 'config/wireplumber/wireplumber.conf.d/disable-hardware.conf').write_text('''
wireplumber.profiles = { main = {
 monitor.alsa = disabled
 monitor.alsa-midi = disabled
 monitor.bluez = disabled
 monitor.bluez-midi = disabled
 monitor.v4l2 = disabled
 monitor.libcamera = disabled
} }
''')
        env = os.environ.copy()
        for key in list(env):
            if key.startswith(('PIPEWIRE_', 'WIREPLUMBER_', 'PULSE_', 'SDL_')) or key in [
                'DISPLAY', 'WAYLAND_DISPLAY', 'XDG_CURRENT_DESKTOP']:
                env.pop(key, None)
        env.update(XDG_RUNTIME_DIR=str(root / 'runtime'), PIPEWIRE_RUNTIME_DIR=str(root / 'runtime'),
                   XDG_CONFIG_HOME=str(root / 'config'), XDG_STATE_HOME=str(root / 'state'),
                   XDG_CACHE_HOME=str(root / 'cache'), XDG_DATA_HOME=str(root / 'data'),
                   PULSE_SERVER='unix:' + str(root / 'runtime/pulse/native'),
                   PULSE_RUNTIME_PATH=str(root / 'runtime/pulse'), PULSE_COOKIE=str(root / 'cookie'),
                   PORTA_AUDIO_PRIVATE_ROOT=str(root), DISPLAY='', WAYLAND_DISPLAY='',
                   QT_QPA_PLATFORM='offscreen', SDL_AUDIODRIVER=driver, PULSE_SINK='porta_playback')
        processes, logs = [], []

        def command(*args):
            result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=15)
            assert result.returncode == 0, (args, result.stdout, result.stderr)
            return result.stdout

        def launch(name, socket=None):
            log = (scratch / (name + '.log')).open('w')
            logs.append(log)
            process = subprocess.Popen([name], env=env, stdout=log, stderr=subprocess.STDOUT)
            processes.append(process)
            if socket:
                for _ in range(100):
                    if (root / socket).exists(): return
                    assert process.poll() is None, f'{name} exited'
                    time.sleep(0.05)
                raise AssertionError(f'{name} socket timeout')

        try:
            command('dbus-update-activation-environment', 'XDG_RUNTIME_DIR', 'XDG_CONFIG_HOME',
                    'XDG_STATE_HOME', 'XDG_CACHE_HOME', 'XDG_DATA_HOME', 'DISPLAY', 'WAYLAND_DISPLAY', 'QT_QPA_PLATFORM')
            launch('pipewire', 'runtime/pipewire-0')
            launch('wireplumber')
            launch('pipewire-pulse', 'runtime/pulse/native')
            command('pactl', 'load-module', 'module-null-sink', 'sink_name=porta_playback',
                    'channels=2', 'rate=48000')
            names = {sink['name'] for sink in json.loads(command('pactl', '-f', 'json', 'list', 'sinks'))}
            assert names <= {'porta_playback', 'auto_null'} and 'porta_playback' in names, names
            for variant, binary in [('before', before), ('after', after)]:
                if selected != 'both' and variant != selected: continue
                # SDL's portal integration must not activate desktop services.
                probe_env = dict(env, DBUS_SESSION_BUS_ADDRESS='unix:path=' + str(root / 'no-bus'))
                with (scratch / f'{variant}-{scenario}.stderr').open('w') as log:
                    probe = subprocess.Popen([binary, scenario], env=probe_env, text=True,
                                             stdout=subprocess.PIPE, stderr=log)
                    processes.append(probe)
                    time.sleep(3)
                    (scratch / f'{variant}-{scenario}-graph.json').write_text(command('pw-dump'))
                    (scratch / f'{variant}-{scenario}-top.txt').write_text(command('pw-top', '-b', '-n', '2'))
                    stdout, _ = probe.communicate(timeout=225)
                assert probe.returncode == 0, (variant, probe.returncode)
                report = json.loads(stdout)
                assert report['detected_packets'] > report['sent_packets'] * 0.85, report
                (scratch / f'{variant}-{scenario}.json').write_text(json.dumps(report, indent=2) + '\n')
                print(variant, scenario, json.dumps(report), flush=True)
        finally:
            for process in reversed(processes):
                if process.poll() is None: process.terminate()
            for process in reversed(processes):
                try: process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            for log in logs: log.close()


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before')
    parser.add_argument('after')
    parser.add_argument('scenario', choices=['steady', 'jitter'], nargs='?', default='steady')
    parser.add_argument('--variant', choices=['before', 'after', 'both'], default='both')
    parser.add_argument('--private-bus', action='store_true')
    parser.add_argument('--driver', choices=['pulseaudio', 'pipewire'], default='pulseaudio')
    args = parser.parse_args()
    before = str(Path(args.before).resolve(strict=True))
    after = str(Path(args.after).resolve(strict=True))
    if args.private_bus:
        run(before, after, args.scenario, args.variant, args.driver)
    else:
        subprocess.run(['dbus-run-session', '--', sys.executable, __file__, '--private-bus',
                        '--variant', args.variant, '--driver', args.driver, before, after, args.scenario], check=True)
