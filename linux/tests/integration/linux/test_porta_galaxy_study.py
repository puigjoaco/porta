#!/usr/bin/python3
"""Deterministic state/safety tests; never launches a compositor or SSH."""
import copy
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import porta_galaxy_study as m

READY = dict(reachable=True, clients=0, ac=True, unattended=True, lid_closed=False, inhibitor_supported=True)


class LogicTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.study = m.Study(self.root)

    def tearDown(self):
        self.study.stop_watchdog()
        self.tmp.cleanup()

    def test_four_conditions_and_lid_and_version(self):
        self.assertEqual(m.conditions({'clients': 0}, READY, READY), [])
        for key, value in [('reachable', False), ('clients', 1), ('ac', False), ('unattended', False),
                           ('lid_closed', True), ('inhibitor_supported', False)]:
            with self.subTest(key=key):
                target = {**READY, key: value}
                self.assertTrue(m.conditions({'clients': 0}, target, READY))
        self.assertTrue(m.conditions({'clients': 1}, READY, READY))
        self.assertTrue(m.conditions({'clients': 0}, READY, {**READY, 'clients': 1}))
        self.assertEqual(m.conditions({'clients': 0}, READY, {'reachable': False}), [])
        self.assertTrue(m.conditions({}, READY))

    def test_original_deadline_and_interrupted_resume(self):
        state = self.study.state
        state['trials'] = {'done': {'attempts': 1, 'status': 'complete', 'path': '/saved', 'history': []},
                           'interrupted': {'attempts': 1, 'status': 'running', 'history': [{'number': 1}]}}
        self.study.save()
        resumed = m.Study(self.root)
        self.assertEqual(resumed.state['deadline_unix'], state['deadline_unix'])
        self.assertEqual(resumed.trial('done', {}), Path('/saved'))
        self.assertEqual(resumed.state['trials']['interrupted']['status'], 'invalid')
        self.assertEqual(resumed.state['trials']['interrupted']['history'][0]['status'], 'invalid')
        self.assertEqual(m.retry_decision(resumed.state['trials']['interrupted'], state['deadline_unix'], time.time()), 'run')

    def test_retry_and_deadline_boundaries(self):
        for attempts in (0, 1, 2):
            self.assertEqual(m.retry_decision({'attempts': attempts}, 100, 99), 'run')
        self.assertEqual(m.retry_decision({'attempts': 3}, 100, 99), 'exhausted')
        self.assertEqual(m.retry_decision({'attempts': 0}, 100, 100), 'deadline')
        self.study.state['deadline_unix'] = time.time()-1
        with patch.object(self.study, 'gate', side_effect=AssertionError('must not gate')):
            self.assertFalse(self.study.wait_ready('galaxybook'))
            self.assertIsNone(self.study.trial('expired', dict(codec='av1', mbps=80)))

    def test_real_process_watchdog_stops_only_owned_process(self):
        # A real disposable child verifies the stop path, rather than mocking kill.
        p = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)'], start_new_session=True)
        unrelated = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)'], start_new_session=True)
        self.study.process = p
        try:
            with patch.object(self.study, 'machine', return_value={'reachable': True, 'clients': 1}):
                self.study.start_watchdog()
                p.wait(timeout=4)
            self.assertIn('tower real client', self.study.watchdog_reason)
            self.assertIsNone(unrelated.poll())
        finally:
            self.study.stop_watchdog()
            for child in (p, unrelated):
                if child.poll() is None:
                    child.terminate()
                child.wait(timeout=3)

    def test_three_failed_attempts_then_exhausted(self):
        with patch.object(self.study, 'wait_ready', return_value=True), patch.object(self.study, 'gate', return_value=True), \
             patch.object(self.study, 'lease', side_effect=m.InterruptedTrial('fake SSH lost')), \
             patch.object(self.study, 'start_watchdog'), patch.object(self.study, 'stop_watchdog'):
            self.assertIsNone(self.study.trial('galaxy-failed', dict(codec='av1', mbps=80)))
        record = self.study.state['trials']['galaxy-failed']
        self.assertEqual(record['attempts'], 3)
        self.assertEqual(record['status'], 'exhausted')
        self.assertEqual(len(record['history']), 3)
        self.assertTrue(all(x['status'] == 'invalid' for x in record['history']))

    def test_command_matrix_and_independent_quality(self):
        settings = m.cells()
        self.assertEqual([c['id'] for c in settings[:4]], ['hevc420-80', 'hevc444-80', 'hevc444-110', 'hevc444-150'])
        cmd = self.study.command(settings[1], self.root/'trial')
        self.assertIn('--yuv444', cmd)
        self.assertEqual(cmd[cmd.index('--events')+1], '600')
        self.assertNotIn('--quality-capture', cmd)
        q = self.study.command(settings[1], self.root/'quality', quality=True)
        self.assertIn('--quality-capture', q)
        self.assertEqual(q[q.index('--control-seconds')+1], '22')
        baseline = self.study.command(settings[1], self.root/'baseline', arm='A')
        self.assertNotIn('--yuv444', baseline)
        self.assertEqual(baseline[baseline.index('--codec')+1], 'av1')

    def test_qualification_threshold_and_drops(self):
        a = {'variants': {i: {'input_to_render': {'p50': 10, 'p95': 20, 'p99': 30}} for i in m.INPUTS}}
        b = copy.deepcopy(a)
        counts = {'received_frames': 100, 'network_dropped_frames': 0, 'pacer_dropped_frames': 0}
        b['variants']['keyboard']['input_to_render']['p50'] += .29
        self.assertTrue(m.paired_analysis([(a, b, counts, counts)]*3)['qualifies'])
        b['variants']['move']['input_to_render']['p95'] += .01
        self.assertFalse(m.paired_analysis([(a, b, counts, counts)]*3)['qualifies'])
        self.assertFalse(m.paired_analysis([(a, a, counts, {**counts, 'pacer_dropped_frames': 1})]*3)['qualifies'])

    def test_deadline_writes_report_and_completion(self):
        self.study.state['deadline_unix'] = time.time()-1
        with patch.object(self.study, 'record_cores'), patch.object(self.study, 'reconcile', return_value=True):
            self.study.run()
        self.assertEqual(json.loads((self.root/'completion.json').read_text())['status'], 'deadline')
        self.assertTrue((self.root/'report-galaxy.md').exists())
        self.assertEqual(len(self.study.state['cells']), 12)

    def run_fake_matrix(self, exhausted=()):
        calls = []
        def fake_trial(name, cell, quality=False, arm='B'):
            calls.append(name)
            if name in exhausted:
                self.study.state['trials'][name] = {'attempts': 3, 'status': 'exhausted', 'history': []}
                return None
            path = self.root/'trials'/name
            path.mkdir(parents=True)
            if cell.get('id') == 'hevc444-80' and arm == 'B':
                self.study.state['trials'][name] = {'attempts': 1, 'status': 'unsupported',
                    'reason': 'Requested codec unavailable; negotiated 0x100', 'history': []}
                return None
            record = {'attempts': 1, 'status': 'complete', 'path': str(path), 'history': []}
            self.study.state['trials'][name] = record
            metrics = dict(psnr=42, ssim=.99, xpsnr=43, chroma_edge_rmse=2)
            if quality:
                frames = [{'source_frame': n, 'regions': {'static-text': {**metrics, 'source_crop': str(path/f'{n}-source.png'),
                            'decoded_crop': str(path/f'{n}-decoded.png')}}} for n in range(8)]
                m.write_json(path/'quality.json', {'mean': {'static-text': metrics}, 'frames': frames})
            else:
                (path/'client').mkdir()
                delta = .31 if cell.get('id') in ('av1-p2', 'av1-quarter') and arm == 'B' else .2 if arm == 'B' else 0
                m.write_json(path/'summary.json', {'variants': {i: {'input_to_render': dict(p50=10+delta, p95=20, p99=30)} for i in m.INPUTS}})
                m.write_json(path/'video-statistics.json', {'host_encode_ms': dict(p50=.5, p95=.6, p99=.7), 'real_mbps': 78})
                m.write_json(path/'client/last-session.log', dict(received_frames=1000, network_dropped_frames=0, pacer_dropped_frames=0))
            return path
        with patch.object(self.study, 'trial', side_effect=fake_trial), patch.object(self.study, 'machine', return_value=READY), \
             patch.object(self.study, 'record_cores'), patch.object(self.study, 'reconcile', return_value=True):
            self.study.run()
        return calls

    def test_missing_baseline_quality_capture_is_a_gap(self):
        self.run_fake_matrix(exhausted=('galaxy-baseline-quality',))
        self.assertEqual(json.loads((self.root/'completion.json').read_text())['status'], 'finished_with_gaps')

    def test_full_matrix_order_adaptive_screening_skips_and_readable_report(self):
        calls = self.run_fake_matrix()
        cells = self.study.state['cells']
        self.assertEqual(cells['hevc444-80']['status'], 'unsupported')
        self.assertEqual(cells['hevc444-110']['status'], 'skipped')
        self.assertEqual(cells['hevc444-150']['status'], 'skipped')
        self.assertEqual(cells['av1-p2']['pairs'], 1)
        self.assertEqual(cells['av1-aq']['pairs'], 3)
        self.assertEqual(cells['av1-quarter']['pairs'], 1)
        self.assertEqual(cells['av1-full']['pairs'], 3)
        self.assertTrue(cells['av1-aq']['qualifies'])
        self.assertFalse(cells['av1-p2']['qualifies'])
        self.assertEqual(calls[-1], 'galaxy-msi-final-defaults-B3')
        self.assertLess(calls.index('galaxy-hevc420-80-B2'), calls.index('galaxy-hevc420-80-A2'))
        report = (self.root/'report-galaxy.md').read_text()
        self.assertIn('baseline-A:', report)
        self.assertIn('42.000/0.990/43.000', report)
        self.assertIn('negotiated 0x100', report)
        self.assertIn('source frame 7', report)
        self.assertEqual(json.loads((self.root/'completion.json').read_text())['status'], 'complete')

    def test_retry_budget_shared_across_cell_arms(self):
        cell = dict(id='shared', codec='av1', mbps=80)
        self.study.state['cell_retries']['shared'] = 2
        self.study.state['trials']['galaxy-shared-B1'] = dict(attempts=1, status='invalid', history=[])
        with patch.object(self.study, 'wait_ready', side_effect=AssertionError('retry must be blocked')):
            self.assertIsNone(self.study.trial('galaxy-shared-B1', cell))
        self.assertEqual(self.study.state['trials']['galaxy-shared-B1']['status'], 'exhausted')

    def test_resume_interrupted_arm_runs_only_next_attempt(self):
        state = self.study.state
        saved = self.root/'saved-A'
        state['trials'] = {'galaxy-resume-A1': dict(attempts=1, status='complete', path=str(saved), history=[]),
                           'galaxy-resume-B1': dict(attempts=1, status='running', history=[{'number': 1, 'path': 'old'}])}
        self.study.save()
        resumed = m.Study(self.root)
        def fake_command(cell, output, quality=False, arm='B'):
            return [sys.executable, '-c', 'import pathlib; p=pathlib.Path('+repr(str(output))+'); p.mkdir(); (p/"summary.json").write_text("{}")']
        def wait_child(client, started):
            return resumed.process.wait(timeout=3)
        with patch.object(resumed, 'wait_ready', return_value=True), patch.object(resumed, 'gate', return_value=True), \
             patch.object(resumed, 'lease'), patch.object(resumed, 'start_watchdog'), patch.object(resumed, 'stop_watchdog'), \
             patch.object(resumed, 'command', side_effect=fake_command), patch.object(resumed, 'watch', side_effect=wait_child):
            self.assertEqual(resumed.trial('galaxy-resume-A1', dict(id='resume')), saved)
            result = resumed.trial('galaxy-resume-B1', dict(id='resume'))
        self.assertTrue((result/'summary.json').exists())
        self.assertEqual(resumed.state['trials']['galaxy-resume-B1']['attempts'], 2)
        self.assertEqual([h['status'] for h in resumed.state['trials']['galaxy-resume-B1']['history']], ['invalid', 'complete'])
        self.assertEqual(resumed.state['cell_retries']['resume'], 1)

    def test_hard_stop_recovers_local_runtime_from_ownership_without_final_manifest(self):
        fake_home = self.root/'home'
        base = fake_home/'.cache/porta/latency-probe/galaxy-owned-123/host'
        artifacts = base/'artifacts'
        artifacts.mkdir(parents=True)
        (artifacts/'proof.txt').write_text('retained')
        result = self.root/'trials/galaxy-owned-attempt1'
        result.mkdir(parents=True)
        m.write_json(result/'runtime-ownership.json', [{'role': 'host', 'machine': 'torre', 'local': True, 'base': str(base)}])
        with patch.object(m.Path, 'home', return_value=fake_home):
            self.assertTrue(self.study.reconcile())
        self.assertEqual((result/'host/proof.txt').read_text(), 'retained')
        self.assertFalse(base.parent.exists())
        self.assertEqual(json.loads((result/'cleanup-pending.json').read_text()), [])


if __name__ == '__main__':
    unittest.main(verbosity=2)
