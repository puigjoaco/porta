#!/usr/bin/python3
"""Read real Plasma session state; lease a PowerDevil automatic-sleep inhibitor.

Can be sent to a remote Python via -c. Never starts a GUI or changes settings.
The pipe lease and finite lifetime make SSH loss release the inhibition.
"""
import glob
import json
import os
from pathlib import Path
import resource
import select
import signal
import subprocess
import sys
import time

APP = 'Porta quality study'
POLICY = 'org.kde.Solid.PowerManagement.PolicyAgent'
PATH = '/org/kde/Solid/PowerManagement/PolicyAgent'
SERVICE = 'org.kde.Solid.PowerManagement'


def session_bus():
    import dbus
    # SSH/user units need the existing graphical session's address, not a new bus.
    for name in glob.glob('/proc/[0-9]*/comm'):
        try:
            proc = Path(name).parent
            if Path(name).read_text().strip() != 'plasmashell' or proc.stat().st_uid != os.getuid():
                continue
            env = dict(x.split('=', 1) for x in (proc/'environ').read_text().split('\0') if '=' in x)
            return dbus.bus.BusConnection(env['DBUS_SESSION_BUS_ADDRESS'])
        except (OSError, KeyError):
            continue
    raise RuntimeError('No accessible Plasma session bus')


def snapshot():
    import dbus
    os.environ['XDG_RUNTIME_DIR'] = f'/run/user/{os.getuid()}'
    installed = json.loads(subprocess.check_output(['porta-hostctl', 'status', '--json'], text=True, timeout=8))
    assert isinstance(installed.get('clients'), list), 'Missing clients list'
    result = {'reachable': True, 'clients': len(installed['clients'])}
    addresses = json.loads(subprocess.check_output(['ip', '-j', '-4', 'address', 'show', 'scope', 'global'], text=True, timeout=5))
    result['lan_ipv4'] = [a['local'] for interface in addresses for a in interface.get('addr_info', []) if a.get('local', '').startswith('192.168.')]
    result['route_to_tower'] = json.loads(subprocess.check_output(['ip', '-j', 'route', 'get', '192.168.4.27'], text=True, timeout=5))
    supplies = []
    for p in Path('/sys/class/power_supply').glob('*'):
        if (p/'online').exists():
            supplies.append({'type': (p/'type').read_text().strip(), 'online': (p/'online').read_text().strip() == '1'})
    result['ac'] = any(p['online'] for p in supplies)
    result['supplies'] = supplies
    system = dbus.SystemBus()
    manager = system.get_object('org.freedesktop.login1', '/org/freedesktop/login1')
    props = dbus.Interface(manager, 'org.freedesktop.DBus.Properties')
    result['lid_closed'] = bool(props.Get('org.freedesktop.login1.Manager', 'LidClosed'))
    sessions = []
    for sid, uid, user, seat, path in dbus.Interface(manager, 'org.freedesktop.login1.Manager').ListSessions():
        if int(uid) != os.getuid():
            continue
        s = dbus.Interface(system.get_object('org.freedesktop.login1', path), 'org.freedesktop.DBus.Properties')
        p = s.GetAll('org.freedesktop.login1.Session')
        if str(p['Type']) == 'wayland' and str(p.get('Class', '')) == 'user':
            sessions.append({'id': str(sid), 'locked': bool(p['LockedHint']), 'idle_hint': bool(p['IdleHint']),
                             'idle_since_monotonic': int(p['IdleSinceHintMonotonic'])})
    bus = session_bus()
    result['screen_locker_active'] = bool(dbus.Interface(bus.get_object('org.freedesktop.ScreenSaver', '/ScreenSaver'),
                                                        'org.freedesktop.ScreenSaver').GetActive())
    result['sessions'] = sessions
    result['unattended'] = bool(sessions) and all(s['locked'] for s in sessions) and result['screen_locker_active']
    result['powerdevil'] = subprocess.check_output(['dpkg-query', '-W', '-f=${Version}', 'powerdevil'], text=True, timeout=8)
    # Only this installed implementation has been inspected for explicit-action bypass.
    result['inhibitor_supported'] = result['powerdevil'].startswith('4:6.6.7-')
    return result


def inhibit(seconds=480):
    import dbus
    bus = session_bus()
    obj = bus.get_object(SERVICE, PATH)
    policy = dbus.Interface(obj, POLICY)
    properties = dbus.Interface(obj, 'org.freedesktop.DBus.Properties')
    cookie = policy.AddInhibition(dbus.UInt32(1), APP, 'Private trial; automatic idle suspend only')
    end = time.monotonic() + min(seconds, 480)
    wall_end = time.time() + min(seconds, 480)
    try:
        # PowerDevil deliberately delays registration five seconds.
        time.sleep(6)
        active = properties.Get(POLICY, 'ActiveInhibitions')
        owned = [list(row) for row in active if str(row[1]) == APP]
        assert owned and all(str(row[0]) == 'sleep' and int(row[4]) & 1 for row in owned), 'Automatic sleep inhibition not active'
        system = dbus.SystemBus()
        manager = dbus.Interface(system.get_object('org.freedesktop.login1', '/org/freedesktop/login1'), 'org.freedesktop.login1.Manager')
        logind_owned = [list(row) for row in manager.ListInhibitors() if str(row[1]) == APP]
        assert not logind_owned, 'Unexpected real logind sleep/lid inhibitor'
        print(json.dumps({'ready': True, 'pid': os.getpid(), 'cookie': int(cookie), 'active': owned, 'logind_owned': logind_owned,
                          'mechanism': 'PowerDevil AddInhibition(InterruptSession=1); no logind sleep inhibitor'}), flush=True)
        while time.monotonic() < end and time.time() < wall_end:
            if select.select([sys.stdin], [], [], min(1, max(0, end-time.monotonic())))[0]:
                # Either explicit release or EOF (SSH/parent disappeared).
                sys.stdin.readline()
                break
    finally:
        policy.ReleaseInhibition(cookie)
        active = properties.Get(POLICY, 'ActiveInhibitions')
        print(json.dumps({'released': int(cookie), 'remaining_owned': [list(x) for x in active if str(x[1]) == APP]}), flush=True)


if __name__ == '__main__':
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    def stop(signum, frame):
        raise SystemExit(128+signum)
    for sig in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        signal.signal(sig, stop)
    if len(sys.argv) > 1 and sys.argv[1] == 'inhibit':
        inhibit(int(sys.argv[2]) if len(sys.argv) > 2 else 480)
    else:
        print(json.dumps(snapshot()), flush=True)
