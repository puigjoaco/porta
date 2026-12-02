#!/usr/bin/env python3
"""Real SDL capture recovery in private virtual KWin; never opens a shared seat.

Usage: ~/.local/bin/heavy python3 tests/run_input_capture_wayland_test.py /build/app
No stream or host is started. All injection targets the private Wayland socket.
"""
import os
from pathlib import Path
import re
import shlex
import signal
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
BUILD = Path(sys.argv[1]).resolve()
if '--inner' in sys.argv:
    runtime = Path(os.environ['XDG_RUNTIME_DIR'])
    assert runtime.name.startswith('porta-input-wayland-')
    log = (runtime / 'kwin.log').open('w')
    kwin = subprocess.Popen(['kwin_wayland', '--virtual', '--width', '800', '--height', '600',
                             '--output-count', '1', '--socket', 'porta-input-test',
                             '--no-lockscreen', '--no-kactivities'], stdout=log, stderr=log)
    print(f'PROCESS private KWin pid={kwin.pid} runtime={runtime}', flush=True)
    try:
        deadline = time.monotonic() + 20
        while not (runtime / 'porta-input-test').is_socket():
            assert kwin.poll() is None, (runtime / 'kwin.log').read_text()
            assert time.monotonic() < deadline, 'Private KWin startup timeout'
            time.sleep(.05)
        subprocess.run([os.environ['PORTA_INPUT_TEST_BINARY']], check=True, timeout=25)
    finally:
        kwin.terminate()
        try:
            kwin.wait(timeout=5)
        except subprocess.TimeoutExpired:
            kwin.kill()
            kwin.wait(timeout=5)
        log.close()
        print(f'CLEAN private KWin pid={kwin.pid} exited={kwin.returncode}', flush=True)
    sys.exit(0)

variables = dict(re.findall(r'^(\w+)\s*=\s*(.*)$',
                           (BUILD / 'Makefile.Release').read_text().replace('\\\n', ' '), re.MULTILINE))
def args(name):
    value = variables[name]
    while '$(' in value:
        value = re.sub(r'\$\((\w+)\)', lambda m: variables.get(m[1], ''), value)
    return shlex.split(value)

with tempfile.TemporaryDirectory(prefix='porta-input-wayland-') as temporary:
    runtime = Path(temporary)
    protocol = ROOT.parent / 'linux/third-party/plasma-wayland-protocols/src/protocols/fake-input.xml'
    subprocess.run(['wayland-scanner', 'client-header', str(protocol), str(runtime / 'fake-input.h')], check=True)
    subprocess.run(['wayland-scanner', 'private-code', str(protocol), str(runtime / 'fake-input.c')], check=True)
    subprocess.run(['cc', '-c', str(runtime / 'fake-input.c'), '-o', str(runtime / 'fake-input.o')], check=True)
    obj = str(runtime / 'test.o')
    binary = str(runtime / 'test')
    subprocess.run(args('CXX') + args('CXXFLAGS') + args('INCPATH') +
                   ['-UNDEBUG', '-fno-access-control', '-I' + temporary, '-c',
                    str(ROOT / 'tests/input_capture_wayland_test.cpp'), '-o', obj], cwd=BUILD, check=True)
    objects = [str(BUILD / obj) for obj in args('OBJECTS') if Path(obj).name != 'main.o']
    wrappers = ['LiSendMousePositionEvent', 'LiSendMouseMoveEvent', 'LiSendMouseButtonEvent',
                'LiSendHighResScrollEvent', 'LiSendHighResHScrollEvent']
    subprocess.run(args('CXX') + args('LFLAGS') + [obj, str(runtime / 'fake-input.o')] + objects +
                   args('LIBS') + ['-Wl,--wrap=' + name for name in wrappers] + ['-o', binary],
                   cwd=BUILD, check=True)
    env = dict(os.environ)
    for key in ('DISPLAY', 'DBUS_SESSION_BUS_ADDRESS', 'SESSION_MANAGER', 'PIPEWIRE_REMOTE'):
        env.pop(key, None)
    for kind in ('CONFIG', 'DATA', 'CACHE', 'STATE'):
        path = runtime / kind.lower()
        path.mkdir()
        env['XDG_' + kind + '_HOME'] = str(path)
    env.update(XDG_RUNTIME_DIR=temporary, WAYLAND_DISPLAY='porta-input-test',
               QT_QPA_PLATFORM='wayland', SDL_VIDEODRIVER='wayland',
               KWIN_WAYLAND_NO_PERMISSION_CHECKS='1', KWIN_COMPOSE='O2',
               QT_NO_XDG_DESKTOP_PORTAL='1', PORTA_INPUT_TEST_BINARY=binary)
    process = subprocess.Popen(['dbus-run-session', '--', sys.executable, __file__, str(BUILD), '--inner'],
                               env=env, start_new_session=True)
    try:
        assert process.wait(timeout=55) == 0
    finally:
        try:
            os.killpg(process.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        process.wait(timeout=5)
