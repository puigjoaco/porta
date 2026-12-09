#!/usr/bin/python3
"""Probe lifecycle regressions with a disposable fake D-Bus child, no GUI."""
import json
import os
from pathlib import Path
import re
import signal
import time
import subprocess
import sys
import tempfile
import unittest

import porta_latency_probe as probe


class LifecycleTest(unittest.TestCase):
    def test_copies_artifacts_and_removes_empty_parent_for_both_local_roles(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for role in ('host', 'client'):
                artifacts = root/'runtime/token'/role/'artifacts'
                artifacts.mkdir(parents=True)
                (artifacts/'proof.txt').write_text(role)
            probe.copy_local_runtime(root/'runtime/token/client', root/'results/client')
            self.assertTrue((root/'runtime/token/host').exists())
            probe.copy_local_runtime(root/'runtime/token/host', root/'results/host')
            self.assertFalse((root/'runtime/token').exists())
            for role in ('host', 'client'):
                self.assertEqual((root/f'results/{role}/proof.txt').read_text(), role)

    def test_every_node_is_asked_to_stop_before_any_wait(self):
        events = []
        class Node:
            def __init__(self, name, alive=True):
                self.name, self.alive, self.stdin = name, alive, self
            def poll(self):
                return None if self.alive else 0
            def write(self, text):
                events.append((self.name, text))
            def flush(self):
                pass
            def communicate(self, timeout=None):
                events.append((self.name, 'wait'))
        host, client, gone = Node('host'), Node('client'), Node('gone', alive=False)
        probe.request_stop([host, None, client, gone])
        self.assertEqual(events, [('host', 'stop\n'), ('client', 'stop\n')])

    def test_pipe_eof_stops_private_group_and_removes_temp_session(self):
        self.run_node_shutdown(False)

    def test_repeated_termination_finishes_private_group_cleanup(self):
        self.run_node_shutdown(True)

    def run_node_shutdown(self, repeat):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            stub = root/'dbus-run-session'
            # This executable replaces dbus-run-session, so no compositor or bus
            # starts. The production node supervisor and group cleanup are real.
            stub.write_text('#!/usr/bin/python3\nimport json,os,pathlib,resource,sys,time\n'
                            'out=pathlib.Path(sys.argv[sys.argv.index("--output")+1])\n'
                            'pin=sys.stdin.readline()\n'
                            'config=pathlib.Path(next(x.split("=",1)[1] for x in sys.argv if x.startswith("--config-file=")))\n'
                            '(out/"child-proof.json").write_text(json.dumps({"pid":os.getpid(), "core":resource.getrlimit(resource.RLIMIT_CORE)[0], "private_config":config.read_text()}))\n'
                            'time.sleep(30)\n')
            stub.chmod(0o700)
            output = root/'runtime/client/artifacts'
            cmd = [sys.executable, str(Path(probe.__file__).resolve()), '--node', 'client', '--address', '127.0.0.1',
                   '--port', '48989', '--output', str(output)]
            p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                 text=True, env={**os.environ, 'PATH': str(root)+':'+os.environ['PATH']})
            p.stdin.write('1234\n');p.stdin.flush()
            line = p.stdout.readline()
            self.assertIn('SESSION ', line)
            # Wait only for the fake child to receive its pipe; finite short wait.
            import time
            end = time.monotonic()+3
            while not (output/'child-proof.json').exists() and time.monotonic()<end:
                time.sleep(.02)
            self.assertTrue((output/'child-proof.json').exists())
            if repeat:
                p.send_signal(signal.SIGTERM)
                time.sleep(.05)
                p.send_signal(signal.SIGTERM)
            else:
                p.stdin.close();p.stdin=None
            tail, errors = p.communicate(timeout=6)
            self.assertEqual(p.returncode, 143, errors)
            self.assertIn('GROUP_CLEAN', tail)
            cwd = Path(re.search(r'cwd=(\S+)', line)[1])
            self.assertFalse(cwd.exists())
            proof = json.loads((output/'child-proof.json').read_text())
            self.assertEqual(proof['core'], 0)
            self.assertNotIn('servicedir', proof['private_config'])
            self.assertFalse((Path('/proc')/str(proof['pid'])).exists())


if __name__ == '__main__':
    unittest.main(verbosity=2)
