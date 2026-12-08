#!/usr/bin/python3
"""Finite, resumable unattended Galaxy picture/latency matrix.

Uses only private probe sessions; the installed host always has priority.
State is atomically replaced after each transition. Re-run with the same root
for recovery; its original 48-hour deadline never moves.
"""
import argparse
import datetime as dt
import json
import os
from pathlib import Path
import resource
import select
import shlex
import signal
import statistics
import subprocess
import sys
import time
import threading

HERE = Path(__file__).resolve().parent
DEFAULT_ROOT = Path.home()/'.cache/agent-scratch/porta/quality-20261208/galaxy'
PHASE = DEFAULT_ROOT.parent
INPUTS = ('keyboard', 'click', 'move')
PCTS = ('p50', 'p95', 'p99')
DROPS = ('network_dropped_frames', 'pacer_dropped_frames')
SSH = ['ssh', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=5', '-o', 'ServerAliveInterval=3', '-o', 'ServerAliveCountMax=2']


def write_json(path, value):
    temporary = path.with_suffix('.tmp')
    temporary.write_text(json.dumps(value, indent=2)+'\n')
    temporary.replace(path)


def now():
    return dt.datetime.now(dt.timezone.utc).isoformat()


def cells():
    result = [dict(id='hevc420-80', codec='hevc', mbps=80),
              dict(id='hevc444-80', codec='hevc', mbps=80, yuv444=True),
              dict(id='hevc444-110', codec='hevc', mbps=110, yuv444=True, needs444=True),
              dict(id='hevc444-150', codec='hevc', mbps=150, yuv444=True, needs444=True)]
    result += [dict(id=f'av1420-{b}', codec='av1', mbps=b) for b in (50, 110, 150)]
    result += [dict(id='av1-p2', codec='av1', mbps=80, preset=2, adaptive=True),
               dict(id='av1-aq', codec='av1', mbps=80, aq=True, adaptive=True),
               dict(id='av1-quarter', codec='av1', mbps=80, twopass='quarter_res', adaptive=True),
               dict(id='av1-full', codec='av1', mbps=80, twopass='full_res', adaptive=True)]
    result += [dict(id='msi-final-defaults', codec='hevc', mbps=30, client='msi', defaults=True)]
    return result


def conditions(tower, target, msi=None):
    reasons = []
    if tower.get('clients') != 0:
        reasons.append('tower real client or status unavailable')
    if not target.get('reachable'):
        reasons.append('target SSH unavailable')
    else:
        if target.get('clients') != 0:
            reasons.append('target real client or status unavailable')
        if not target.get('ac'):
            reasons.append('target not on AC')
        if not target.get('unattended'):
            reasons.append('target not locked in both logind and Plasma ScreenSaver')
        if target.get('lid_closed', True):
            reasons.append('target lid closed or unknown')
        if not target.get('inhibitor_supported'):
            reasons.append('PowerDevil version not verified for safe lid/manual suspend')
    if msi and msi.get('reachable') and msi.get('clients') != 0:
        reasons.append('MSI real client or status unavailable')
    return reasons


def paired_analysis(pairs):
    if not pairs:
        return {'qualifies': False, 'pairs': 0}
    deltas = {i: {p: statistics.median([b['variants'][i]['input_to_render'][p]-a['variants'][i]['input_to_render'][p]
                                      for a, b, ac, bc in pairs]) for p in PCTS} for i in INPUTS}
    rates = {arm: {k: sum(pair[j][k] for pair in pairs)/max(1, sum(pair[j]['received_frames'] for pair in pairs))
                   for k in DROPS} for arm, j in (('a', 2), ('b', 3))}
    return {'pairs': len(pairs), 'median_paired_delta_ms': deltas, 'drop_rates': rates,
            'qualifies': all(deltas[i]['p50'] <= .3 and deltas[i]['p95'] <= 0 and deltas[i]['p99'] <= 0 for i in INPUTS)
                         and all(rates['b'][k] <= rates['a'][k] for k in DROPS)}


def retry_decision(record, deadline, clock):
    if clock >= deadline:
        return 'deadline'
    if record.get('attempts', 0) >= 3:
        return 'exhausted'
    return 'run'


class InterruptedTrial(Exception):
    pass


class Study:
    def __init__(self, root, smoke=False, poll=30):
        self.root = Path(root)
        self.root.mkdir(parents=True, exist_ok=True)
        self.smoke, self.poll = smoke, poll
        self.state_path = self.root/'state.json'
        if self.state_path.exists():
            self.state = json.loads(self.state_path.read_text())
        else:
            start = time.time()
            self.state = {'schema': 1, 'start': now(), 'start_unix': start,
                          'deadline_unix': start+(1800 if smoke else 48*3600), 'trials': {}, 'cells': {}, 'cell_retries': {}, 'events': [],
                          'unit': os.environ.get('PORTA_STUDY_UNIT'), 'pid': os.getpid(), 'ports': [48984, 48989, 48990, 48998, 48999, 49000, 49010]}
        # A running attempt cannot become evidence after an orchestrator restart.
        for name, trial in self.state['trials'].items():
            if trial.get('status') == 'running':
                trial['status'] = 'invalid'
                trial['reason'] = 'runner interrupted; partial trial excluded'
                if trial.get('history'):
                    trial['history'][-1].update(status='invalid', reason=trial['reason'])
                self.event('recovered interrupted trial', trial=name)
        self.state.setdefault('cell_retries', {})
        self.save()
        self.process = None
        self.inhibitor = None
        self.stopping = False
        self.watchdog_stop = None
        self.watchdog_reason = None
        self.watchdog_thread = None

    def save(self):
        self.state['pid'] = os.getpid()
        write_json(self.state_path, self.state)

    def event(self, message, **extra):
        entry = {'time': now(), 'message': message, **extra}
        self.state['events'].append(entry)
        self.state['events'] = self.state['events'][-200:]
        print(json.dumps(entry), flush=True)

    def remaining(self):
        return self.state['deadline_unix']-time.time()

    def machine(self, host):
        try:
            if host == 'torre':
                raw = subprocess.check_output(['env', f'XDG_RUNTIME_DIR=/run/user/{os.getuid()}', 'porta-hostctl', 'status', '--json'], text=True, timeout=4)
                status = json.loads(raw)
                return {'reachable': True, 'clients': len(status['clients'])}
            source = (HERE/'porta_study_guard.py').read_text()
            raw = subprocess.check_output(SSH+[host, shlex.join(['python3', '-c', source])], text=True, stderr=subprocess.PIPE, timeout=18)
            return json.loads(raw)
        except subprocess.CalledProcessError as error:
            # SSH connected but the status helper failed: don't mislabel an
            # online MSI as absent and silently ignore its unknown clients.
            return {'reachable': error.returncode != 255, 'error': type(error).__name__}
        except Exception as error:
            return {'reachable': False, 'error': type(error).__name__}

    def gate(self, client):
        tower = self.machine('torre')
        target = self.machine(client)
        other = self.machine('msi') if client != 'msi' else None
        reasons = conditions(tower, target, other)
        self.event('conditions', client=client, tower=tower, target=target, msi=other, waiting=reasons)
        self.save()
        return not reasons

    def wait_ready(self, client):
        while self.remaining() > 0 and not self.stopping:
            if self.gate(client):
                if self.reconcile():
                    return True
                self.event('waiting for runtime cleanup')
            time.sleep(max(0, min(self.poll, self.remaining())))
        return False

    def reconcile(self):
        """Recover only manifests emitted by this study, after a dropped SSH link."""
        clean = True
        # A hard unit stop can happen before the probe emits cleanup-pending.
        # Recover from its earlier ownership ledger as well.
        for ownership in self.root.glob('trials/*/runtime-ownership.json'):
            manifest = ownership.parent/'cleanup-pending.json'
            if not manifest.exists():
                records = json.loads(ownership.read_text())
                write_json(manifest, [{**r, 'error': 'probe interrupted before cleanup manifest'} for r in records])
        for manifest in self.root.glob('trials/*/cleanup-pending.json'):

            pending = json.loads(manifest.read_text())
            remaining = []
            for item in pending:
                host, base = item['machine'], Path(item['base'])
                # Probe paths are generated under this exact ownership root.
                expected = Path.home()/'.cache/porta/latency-probe'
                if expected not in base.parents or not base.parent.name.startswith(('galaxy-', 'smoke-')):
                    remaining.append(item)
                    continue
                try:
                    code = ("import json,os,pathlib,signal,time\n"
                            "b=pathlib.Path("+repr(str(base))+")\n"
                            "f=b/'node-owner.json'; d=json.loads(f.read_text()) if f.exists() else {}\n"
                            "p=d.get('pid',0); c=pathlib.Path('/proc')/str(p)/'cmdline'\n"
                            "def owned():\n"
                            " try: return p>1 and str(b/'artifacts').encode() in c.read_bytes().split(bytes([0]))\n"
                            " except FileNotFoundError: return False\n"
                            "if owned(): os.kill(p,signal.SIGTERM)\n"
                            "end=time.monotonic()+15\n"
                            "while owned() and time.monotonic()<end: time.sleep(.1)\n"
                            "assert not owned(), 'Node cleanup timeout'\n"
                            "print('present' if b.exists() else 'absent')\n")
                    inspect = ['python3', '-c', code] if item.get('local') else SSH+[host, shlex.join(['python3', '-c', code])]
                    status = subprocess.check_output(inspect,
                                                     text=True, timeout=25, stderr=subprocess.DEVNULL).strip()
                    if status == 'present':
                        destination = manifest.parent/item.get('role', base.name)
                        # Existing copied artifacts are merged, not nested.
                        destination.mkdir(exist_ok=True)
                        if item.get('local'):
                            import shutil
                            shutil.copytree(base/'artifacts', destination, dirs_exist_ok=True)
                        else:
                            subprocess.run(['scp', '-q', '-o', 'ConnectTimeout=5', '-r', f'{host}:{base}/artifacts/.', str(destination)], check=True, timeout=60)
                        remove = "import pathlib,shutil; b=pathlib.Path("+repr(str(base))+"); shutil.rmtree(b); b.parent.rmdir() if not any(b.parent.iterdir()) else None"
                        remove_cmd = ['python3', '-c', remove] if item.get('local') else SSH+[host, shlex.join(['python3', '-c', remove])]
                        subprocess.run(remove_cmd, check=True, timeout=15)
                    self.event('reconciled runtime', machine=host, base=str(base))
                except Exception as error:
                    item['error'] = type(error).__name__
                    remaining.append(item)
            write_json(manifest, remaining)
            clean &= not remaining
        return clean

    def lease(self, client, log):
        source = (HERE/'porta_study_guard.py').read_text()
        self.inhibitor = subprocess.Popen(SSH+[client, shlex.join(['python3', '-c', source, 'inhibit', '480'])],
                                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, text=True, start_new_session=True)
        if not select.select([self.inhibitor.stdout], [], [], 15)[0]:
            raise InterruptedTrial('inhibitor did not become ready')
        line = self.inhibitor.stdout.readline()
        log.write(line); log.flush()
        try:
            ready = json.loads(line)
            assert ready.get('ready')
        except (ValueError, AssertionError):
            raise InterruptedTrial('PowerDevil inhibitor unavailable')
        self.event('inhibitor active', machine=client, **ready)

    def release(self, log):
        if self.inhibitor is None:
            return
        p = self.inhibitor
        try:
            if p.poll() is None:
                p.stdin.write('release\n'); p.stdin.flush()
            output, _ = p.communicate(timeout=12)
            log.write(output); log.flush()
        except (OSError, subprocess.TimeoutExpired):
            p.terminate()
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                p.kill(); p.wait()
        self.inhibitor = None

    def stop_process(self):
        if self.process is None or self.process.poll() is not None:
            return
        # Signal only the probe leader: it runs its node cleanup and copies logs.
        self.process.terminate()
        try:
            self.process.wait(timeout=100)
        except subprocess.TimeoutExpired:
            os.killpg(self.process.pid, signal.SIGTERM)
            try:
                self.process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                os.killpg(self.process.pid, signal.SIGKILL); self.process.wait()

    def command(self, cell, output, quality=False, arm='B'):
        client = cell.get('client', 'msi' if self.smoke else 'galaxybook')
        msi = client == 'msi'
        setting = dict(codec='hevc' if msi else 'av1', mbps=30 if cell.get('defaults') else 80) if arm == 'A' else cell
        if self.smoke:
            setting = dict(codec='hevc', mbps=30)
        command = ['python3', str(HERE/'porta_latency_probe.py'), '--host', 'torre', '--client', client,
                   '--address', '192.168.4.27', '--codec', setting['codec'], '--fps', '120',
                   '--width', '1920' if msi else '2880', '--height', '1080' if msi else '1800',
                   '--bitrate', str(setting['mbps']*1000), '--events', '30' if self.smoke else '600',
                   '--host-binary', str(PHASE/'host-build/porta-host'),
                   '--client-binary', str(PHASE/('client-normal' if cell.get('defaults') else 'client-build')/'app/porta'),
                   '--scene-binary', str(PHASE/'scene/porta-latency-scene'),
                   '--quality-source', str(PHASE/('source-msi.bgra' if msi else 'source-galaxy.bgra')),
                   '--output', str(output), '--nvenc-preset', str(setting.get('preset', 1)),
                   '--nvenc-twopass', setting.get('twopass', 'disabled')]
        if setting.get('aq'):
            command.append('--nvenc-spatial-aq')
        if setting.get('yuv444'):
            command.append('--yuv444')
        if cell.get('defaults') and arm == 'B':
            command.append('--nvenc-defaults')
        if quality:
            command += ['--quality-capture', '--control-seconds', '22']
        return command

    def start_watchdog(self):
        # Remote SSH checks must never delay the tower's two-second priority poll.
        self.watchdog_reason = None
        self.watchdog_stop = threading.Event()
        def priority():
            while not self.watchdog_stop.is_set():
                tower = self.machine('torre')
                if tower.get('clients') != 0:
                    self.watchdog_reason = 'watchdog: tower real client or status unavailable'
                elif self.stopping or self.remaining() <= 0:
                    self.watchdog_reason = 'stopped or deadline'
                if self.watchdog_reason:
                    child = self.process
                    if child is not None and child.poll() is None:
                        try:
                            child.terminate()
                        except ProcessLookupError:
                            pass
                    return
                self.watchdog_stop.wait(2)
        self.watchdog_thread = threading.Thread(target=priority, daemon=True)
        self.watchdog_thread.start()

    def stop_watchdog(self):
        if self.watchdog_stop:
            self.watchdog_stop.set()
            self.watchdog_thread.join(timeout=6)

    def watch(self, client, started):
        """Tower watchdog is independent; remote safety checks every ten seconds."""
        next_remote = 0
        while self.process.poll() is None:
            if self.watchdog_reason:
                raise InterruptedTrial(self.watchdog_reason)
            if self.stopping or self.remaining() <= 0:
                raise InterruptedTrial('stopped or 48-hour deadline')
            if time.monotonic()-started > 430:
                raise InterruptedTrial('trial timeout 430 seconds')
            if self.inhibitor is not None and self.inhibitor.poll() is not None:
                raise InterruptedTrial('watchdog: inhibitor lease ended')
            if time.monotonic() >= next_remote:
                target = self.machine(client)
                other = self.machine('msi') if client != 'msi' else None
                reasons = conditions({'clients': 0}, target, other)
                if reasons:
                    raise InterruptedTrial('watchdog: '+', '.join(reasons))
                next_remote = time.monotonic()+10
            time.sleep(.2)
        if self.watchdog_reason:
            raise InterruptedTrial(self.watchdog_reason)
        return self.process.returncode

    def trial(self, name, cell, quality=False, arm='B'):
        record = self.state['trials'].setdefault(name, {'attempts': 0, 'history': []})
        if record.get('status') == 'complete':
            return Path(record['path'])
        client = cell.get('client', 'msi' if self.smoke else 'galaxybook')
        retry_key = cell.get('id', 'baseline')
        while retry_decision(record, self.state['deadline_unix'], time.time()) == 'run':
            if record['attempts']:
                used = self.state['cell_retries'].get(retry_key, 0)
                if used >= 2:
                    record['status'] = 'exhausted'
                    record['reason'] = 'cell retry budget exhausted (two retries total)'
                    self.save(); return None
            if not self.wait_ready(client):
                return None
            # Nonblocking lock prevents a second study/build from overlapping.
            import fcntl
            lock = (Path.home()/'.cache/porta/latency-probe.lock').open('a')
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                lock.close(); time.sleep(min(self.poll, max(0, self.remaining()))); continue
            try:
                # Recheck all four conditions *inside* the trial's flock.
                if not self.gate(client):
                    continue
                if record['attempts']:
                    self.state['cell_retries'][retry_key] = self.state['cell_retries'].get(retry_key, 0)+1
                record['attempts'] += 1
                output = self.root/'trials'/f'{name}-attempt{record["attempts"]}'
                output.parent.mkdir(exist_ok=True)
                record.update(status='running', path=str(output))
                attempt = {'number': record['attempts'], 'path': str(output), 'started': now()}
                record['history'].append(attempt)
                self.save()
                reason = None
                with (output.with_suffix('.log')).open('a') as log:
                    try:
                        self.start_watchdog()
                        self.lease(client, log)
                        if self.watchdog_reason:
                            raise InterruptedTrial(self.watchdog_reason)
                        command = self.command(cell, output, quality, arm)
                        self.event('trial started', name=name, attempt=record['attempts'], command=command)
                        self.process = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT,
                                                        start_new_session=True, pass_fds=(lock.fileno(),))
                        self.state['active'] = {'pid': self.process.pid, 'client': client, 'output': str(output)}
                        self.save()
                        rc = self.watch(client, time.monotonic())
                        if rc:
                            raise InterruptedTrial(f'probe exited {rc}; '+self.failure_reason(output.with_suffix('.log')))
                        # Avoid accepting a trial when a real client arrived during teardown.
                        if not self.gate(client):
                            raise InterruptedTrial('conditions changed at trial completion')
                        if not (output/'summary.json').exists():
                            raise InterruptedTrial('missing validated summary')
                        if quality:
                            cmd = [str(PHASE/'venv/bin/python'), str(HERE/'porta_quality_probe.py'), 'analyze',
                                   '--source', str(PHASE/('source-msi.bgra' if client == 'msi' else 'source-galaxy.bgra')), '--trial', str(output)]
                            self.process = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
                            # Analysis is bounded and yields to real streaming too.
                            if self.watch(client, time.monotonic()):
                                raise InterruptedTrial('quality analysis failed')
                        if self.watchdog_reason:
                            raise InterruptedTrial(self.watchdog_reason)
                        record['status'] = attempt['status'] = 'complete'
                        self.event('trial complete', name=name, path=str(output))
                    except (InterruptedTrial, subprocess.SubprocessError, OSError) as error:
                        reason = str(error)
                        self.stop_process()
                        record['status'] = attempt['status'] = 'invalid'
                        record['reason'] = attempt['reason'] = reason
                        self.event('trial invalid', name=name, reason=reason)
                    finally:
                        self.stop_watchdog()
                        self.process = None
                        self.release(log)
                        self.state.pop('active', None)
                        attempt['ended'] = now()
                        self.save()
                if not reason:
                    return output
                # Proven codec/profile negotiation failures are not transient.
                text = output.with_suffix('.log').read_text(errors='replace')
                if cell.get('yuv444') and any(x in text for x in ('Requested codec unavailable', 'Requested host encoder unavailable', 'Failed to initialize video decoder', 'No functioning video decoder')):
                    record['status'] = 'unsupported'; self.save(); return None
            finally:
                lock.close()
        if record.get('status') != 'unsupported':
            record['status'] = 'exhausted' if self.remaining() > 0 else 'deadline'
        self.save()
        return None

    @staticmethod
    def failure_reason(log):
        lines = log.read_text(errors='replace').splitlines()
        return next((x for x in reversed(lines) if x.startswith(('AssertionError:', 'RuntimeError:', 'TimeoutError:'))), 'see trial log')

    def pairs(self, paths):
        result = []
        for a, b in paths:
            if a is not None and b is not None:
                result.append(tuple(json.loads((p/f).read_text()) for p, f in
                                    ((a, 'summary.json'), (b, 'summary.json'), (a, 'client/last-session.log'), (b, 'client/last-session.log'))))
        return result

    def run(self):
        sequence = [dict(id='smoke-hevc420', codec='hevc', mbps=30, client='msi')] if self.smoke else cells()
        # A baseline capture is shared by every Galaxy candidate.
        if not self.smoke:
            self.trial('galaxy-baseline-quality', dict(codec='av1', mbps=80), quality=True, arm='A')
        for cell in sequence:
            if self.remaining() <= 0 or self.stopping:
                break
            cid = cell['id']
            if cell.get('needs444') and not self.state['cells'].get('hevc444-80', {}).get('negotiated'):
                self.state['cells'][cid] = {'status': 'skipped', 'reason': 'HEVC 4:4:4 cell 2 did not prove NVENC + VAAPI 4:4:4'}
                self.save(); continue
            if cell.get('defaults') and not self.machine('msi').get('reachable'):
                self.state['cells'][cid] = {'status': 'skipped', 'reason': 'MSI unavailable for final optional defaults check'}
                self.save(); continue
            paths = []
            count = 1 if self.smoke or cell.get('adaptive') else 3
            pair = 1
            unsupported = False
            while pair <= count and self.remaining() > 0 and not self.stopping:
                # Reverse every second pair to reduce order/drift effects.
                order = ('A', 'B') if pair % 2 else ('B', 'A')
                arms = {}
                for arm in order:
                    arms[arm] = self.trial(('smoke-' if self.smoke else 'galaxy-')+f'{cid}-{arm}{pair}', cell, arm=arm)
                    if arms[arm] is None:
                        unsupported = True
                        break
                if unsupported:
                    break
                paths.append((arms['A'], arms['B']))
                analysis = paired_analysis(self.pairs(paths))
                if cell.get('adaptive') and pair == 1 and analysis['qualifies']:
                    count = 3
                pair += 1
            analysis = paired_analysis(self.pairs(paths))
            complete = len(paths) == count and (count == 3 or self.smoke or cell.get('adaptive') and not analysis['qualifies'])
            analysis['qualifies'] &= len(paths) == 3 and not self.smoke
            analysis.update(status='complete' if complete else 'incomplete', settings=cell, target_pairs=count,
                            pair_paths=[[str(a), str(b)] for a, b in paths], negotiated=bool(paths) if cell.get('yuv444') else None)
            if not complete:
                failures = [t for name, t in self.state['trials'].items() if f'{cid}-B' in name and t.get('status') == 'unsupported']
                if failures:
                    analysis.update(status='unsupported', reason=failures[-1].get('reason', 'hardware profile unavailable'))
                else:
                    analysis['reason'] = 'required pair missing; see invalid/skipped attempts'
            if not self.smoke and not cell.get('defaults') and paths:
                quality = self.trial(f'galaxy-{cid}-quality', cell, quality=True)
                analysis['quality_path'] = str(quality) if quality else None
            self.state['cells'][cid] = analysis
            self.save()
            self.report('running')
        status = 'stopped' if self.stopping else 'deadline' if self.remaining() <= 0 else 'complete'
        for cell in sequence:
            if cell['id'] not in self.state['cells']:
                self.state['cells'][cell['id']] = {'status': 'skipped', 'reason': status+' before this cell'}
        baseline_quality = self.smoke or self.state['trials'].get('galaxy-baseline-quality', {}).get('status') == 'complete'
        if status == 'complete' and (not baseline_quality or any(c.get('status') == 'incomplete' or ('quality_path' in c and not c['quality_path']) for c in self.state['cells'].values())):
            status = 'finished_with_gaps'
        cleanup_complete = self.reconcile()
        if not cleanup_complete and status == 'complete':
            status = 'finished_with_gaps'
        self.state['cleanup_complete'] = cleanup_complete
        self.record_cores()
        self.report(status)
        write_json(self.root/'completion.json', {'status': status, 'finished': now(), 'deadline_unix': self.state['deadline_unix'],
                   'cells': self.state['cells'], 'report': str(self.root/'report-galaxy.md'), 'state': str(self.state_path)})
        self.event('runner ended', status=status)
        self.save()

    def record_cores(self):
        self.state['coredumps'] = {}
        for host in ('torre', 'galaxybook'):
            command = ['coredumpctl', '--no-pager', 'list', '--since', '@'+str(int(self.state['start_unix']))]
            try:
                p = subprocess.run(command if host == 'torre' else SSH+[host, shlex.join(command)],
                                   text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=20)
                text = p.stdout
                result = {'exit': p.returncode, 'output': text}
            except Exception as error:
                result = {'unavailable': str(error)}
            path = self.root/f'coredumps-{host}.txt'
            path.write_text(json.dumps(result, indent=2)+'\n')
            self.state['coredumps'][host] = {'path': str(path), **result}
        self.save()

    def report(self, status):
        def fmt(x):
            return '—' if x is None else f'{x:.3f}' if isinstance(x, (int, float)) else str(x)
        lines = ['# Galaxy picture versus latency', '', f'Status: **{status}**. Started {self.state["start"]}. Deadline {dt.datetime.fromtimestamp(self.state["deadline_unix"], dt.timezone.utc).isoformat()}.', '',
                 'Baseline A: AV1 4:2:0, 80 Mbps, NVENC P1, AQ off, single pass, 2880×1800 at 120 Hz. Each event trial has 600 interleaved inputs. Pairs alternate A/B then B/A. Quality captures are separate, passive, eight PNGs. Endpoint: input API → GPU render complete before swap, not physical input-to-photon.', '',
                 'Qualification: three valid pairs; for every input, median paired Δp50 ≤ +0.3 ms, Δp95 ≤ 0 and Δp99 ≤ 0; neither aggregate network nor pacer drop rate increases. Single-pair adaptive rejects are screening results. Drops are rates normalized by received frames, as in phase 1.', '',
                 '| Cell/settings | Pairs/status | Encode p50/p95/p99 ms | Input→render p50/p95/p99 ms (K; click; move) | Network/pacer drops (counts; rates) | Real payload Mbps | Quality PSNR/SSIM/XPSNR (static text) | Chroma-edge RMSE (static text) | Qualifies; worst paired Δp50/p95/p99 ms |',
                 '|---|---|---|---|---|---|---|---|---|']
        report_cells = [dict(id='smoke-hevc420')] if self.smoke else [dict(id='baseline-A', codec='av1', mbps=80)]+cells()
        for cell in report_cells:
            cid = cell['id']; record = self.state['cells'].get(cid, {})
            if cid == 'baseline-A':
                baseline_paths = [t['path'] for name, t in self.state['trials'].items()
                                  if t.get('status') == 'complete' and '-A' in name and 'msi-final-defaults' not in name]
                record = {'status': 'reference', 'pairs': len(baseline_paths), 'target_pairs': 'all valid A',
                          'pair_paths': [[p, p] for p in baseline_paths],
                          'quality_path': self.state['trials'].get('galaxy-baseline-quality', {}).get('path')
                                          if self.state['trials'].get('galaxy-baseline-quality', {}).get('status') == 'complete' else None,
                          'settings': cell}

            all_paths = [Path(pair[1]) for pair in record.get('pair_paths', [])]
            summaries = [json.loads((p/'summary.json').read_text()) for p in all_paths]
            videos = [json.loads((p/'video-statistics.json').read_text()) for p in all_paths]
            counts = [json.loads((p/'client/last-session.log').read_text()) for p in all_paths]
            med = lambda vals: statistics.median([v for v in vals if v is not None]) if any(v is not None for v in vals) else None
            latency = '; '.join('/'.join(fmt(med([s['variants'][i]['input_to_render'][p] for s in summaries])) for p in PCTS) for i in INPUTS)
            quality_path = record.get('quality_path')
            q = json.loads((Path(quality_path)/'quality.json').read_text()) if quality_path and (Path(quality_path)/'quality.json').exists() else {}
            qm = q.get('mean', {}).get('static-text', {})
            settings = record.get('settings', cell)
            drops = '/'.join(str(sum(c[k] for c in counts)) for k in DROPS)+'; '+('/'.join(fmt(sum(c[k] for c in counts)/max(1, sum(c['received_frames'] for c in counts))) if counts else '—' for k in DROPS))
            delta = record.get('median_paired_delta_ms')
            qualification = ('reference' if cid == 'baseline-A' else str(record.get('qualifies', False))) + ('; '+ '/'.join(fmt(max(delta[i][p] for i in INPUTS)) for p in PCTS) if delta else '')
            lines.append('| '+ ' | '.join([f'{cid}: {settings.get("codec", "")} {"4:4:4" if settings.get("yuv444") else "4:2:0"} {settings.get("mbps", "")} Mbps P{settings.get("preset", 1)} AQ={settings.get("aq", False)} pass={settings.get("twopass", "disabled")}',
                f'{record.get("pairs", 0)}/{record.get("target_pairs", 3)} {record.get("status", "pending")} '+record.get('reason', ''),
                '/'.join(fmt(med([v['host_encode_ms'][p] for v in videos])) for p in PCTS), latency, drops,
                fmt(med([v.get('real_mbps') for v in videos])), '/'.join(fmt(qm.get(k)) for k in ('psnr', 'ssim', 'xpsnr')),
                fmt(qm.get('chroma_edge_rmse')), qualification])+' |')
        qualified = [cid for cid, c in self.state['cells'].items() if c.get('qualifies') and cid != 'msi-final-defaults']
        lines += ['', 'Latency-qualified Galaxy candidates (three valid pairs): '+(', '.join(qualified) if qualified else 'none measured yet' if status in ('waiting', 'running') else 'none')+'.']
        ranked = []
        baseline_quality = self.state['trials'].get('galaxy-baseline-quality', {})
        quality_paths = [('baseline-A', baseline_quality.get('path') if baseline_quality.get('status') == 'complete' else None)]
        quality_paths += [(cid, self.state['cells'][cid].get('quality_path')) for cid in qualified]
        for cid, path in quality_paths:
            if path and (Path(path)/'quality.json').exists():
                quality = json.loads((Path(path)/'quality.json').read_text())['mean']['static-text']
                ranked.append((cid, quality))
        if ranked:
            edge = min(ranked, key=lambda x: x[1]['chroma_edge_rmse'])
            psnr = max(ranked, key=lambda x: x[1]['psnr'])
            lines += [f'Among the latency-qualified settings and baseline, best measured coloured-text edge preservation: **{edge[0]}**, chroma-edge RMSE {edge[1]["chroma_edge_rmse"]:.3f} (lower is better). Highest static-text PSNR: **{psnr[0]}**, {psnr[1]["psnr"]:.3f} dB. These are separate metrics; the report does not combine incompatible quality measures into an invented score.']
        lines += ['', 'Numbers are medians across valid candidate trials; exact per-pair baseline/candidate paths and all per-input deltas are in state.json. A dash means no measurement. Explicit-versus-compiled defaults use HEVC 1080p120, 30 Mbps on MSI and the normal client (payload Mbps unavailable by design).', '', '## Baseline and same-region crops', '']
        for name, trial in self.state['trials'].items():
            if 'quality' not in name or trial.get('status') != 'complete':
                continue
            path = Path(trial['path']); q = json.loads((path/'quality.json').read_text())
            lines += [f'- {name}: metrics [{path/"quality.json"}]({path/"quality.json"}); eight full PNGs in {path/"client"}; static text '+json.dumps(q['mean']['static-text'])]
            for frame in q['frames']:
                r = frame['regions']['static-text']
                lines.append(f'  - source frame {frame["source_frame"]}: [source]({r["source_crop"]}), [decoded]({r["decoded_crop"]}). Galaxy bounds x=32..1408, y=104..812; 4:2:0/4:4:4 use identical bounds.')
        lines += ['', '## Invalid and skipped attempts', '']
        for name, trial in self.state['trials'].items():
            for attempt in trial['history']:
                if attempt.get('status') != 'complete':
                    lines.append(f'- {name} attempt {attempt["number"]}: {attempt.get("reason", trial.get("reason", "interrupted"))}; {attempt["path"]}.log')
            if trial.get('status') in ('exhausted', 'deadline', 'unsupported'):
                lines.append(f'- {name}: {trial["status"]}; {trial.get("reason", "deadline")}.')
        for cid, cell in self.state['cells'].items():
            if cell.get('status') == 'skipped':
                lines.append(f'- {cid}: skipped; {cell["reason"]}.')
        lines += ['', '## Safety and cleanup', '',
                  'Eligibility: SSH, no real clients on tower/Galaxy/reachable MSI, AC, lid open, and both logind LockedHint + Plasma ScreenSaver.GetActive. IdleHint is zero and GetSessionIdleTime is unsupported on tested Plasma Wayland; neither is used. Tower watchdog checks every 2 seconds; remote conditions every 10 seconds. An interrupted attempt never counts as evidence. A cell has at most two retries in total across its event arms and quality capture.', '',
                  'PowerDevil 6.6.7 AddInhibition(InterruptSession=1), held only during a trial; verified active after its five-second registration delay and released in finally/pipe EOF. No logind sleep/handle-lid inhibitor is acquired. Finite remote lease ≤480 s. Lid/manual actions remain explicit and bypass policies in the installed version; no machine was suspended to test it.', '',
                  f'Evidence: {DEFAULT_ROOT/"evidence/msi-inhibitor.txt"}; {DEFAULT_ROOT/"evidence/msi-state.json"}. Source: [policy enum](https://raw.githubusercontent.com/KDE/powerdevil/v6.6.7/daemon/powerdevilpolicyagent.h), [idle suspend](https://raw.githubusercontent.com/KDE/powerdevil/v6.6.7/daemon/actions/bundled/suspendsession.cpp), [lid explicit action](https://raw.githubusercontent.com/KDE/powerdevil/v6.6.7/daemon/actions/bundled/handlebuttonevents.cpp), [explicit bypass](https://raw.githubusercontent.com/KDE/powerdevil/v6.6.7/daemon/powerdevilaction.cpp).', '',
                  'Each trial owns its process groups, private D-Bus with no activation directories, temporary credentials and runtime manifest. Core dumps are disabled. Artifacts copy back before runtime deletion; interrupted SSH cleanup is retried from exact ownership manifests. No installed service/config/pairing changes.', '']
        pending = {str(p): json.loads(p.read_text()) for p in self.root.glob('trials/*/cleanup-pending.json') if json.loads(p.read_text())}
        lines += ['Runtime cleanup still pending: '+json.dumps(pending),
                  '', '## Coredumps since unit start', '']
        for host, result in self.state.get('coredumps', {}).items():
            lines += [f'### {host}', '```', json.dumps(result, indent=2), '```']
        (self.root/'report-galaxy.md').write_text('\n'.join(lines)+'\n')


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=DEFAULT_ROOT)
    p.add_argument('--smoke', action='store_true')
    p.add_argument('--poll', type=float, default=30)
    args = p.parse_args()
    import fcntl
    args.root.mkdir(parents=True, exist_ok=True)
    supervisor_lock = (args.root/'supervisor.lock').open('a')
    try:
        fcntl.flock(supervisor_lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        raise SystemExit('A study supervisor already owns this result root')
    study = Study(args.root, args.smoke, args.poll)
    def stop(sig, frame):
        study.stopping = True
    for sig in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        signal.signal(sig, stop)
    study.event('runner started', pid=os.getpid(), root=str(args.root), deadline_unix=study.state['deadline_unix'])
    study.save()
    study.report('waiting')
    try:
        study.run()
    finally:
        study.stop_process()


if __name__ == '__main__':
    main()
