# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import as_csv
from fused_bound_evidence import ROOT, check_bounds, ledger, study, words
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash


class FusedBound(unittest.TestCase):
    def test_portable_route_and_returned_work(self):
        with (ZipFile(ROOT/'m5-fused-bound.zip') as run,
              ZipFile(ROOT/'studypc-span-refill.zip') as previous,
              TemporaryDirectory() as tmp):
            pins = json.loads(run.read('archive-sha256.json'))
            self.assertCountEqual(run.namelist(), [*pins, 'archive-sha256.json'])
            for name, digest in pins.items():
                self.assertEqual(sha256(run.read(name)).hexdigest(), digest, name)
            rows = study(run.read, 'checks/video.log')
            self.assertEqual(len(rows), 24)
            self.assertEqual(as_csv(rows), run.read('entries.csv').decode())
            self.assertEqual(as_csv(rows), (ROOT/'m5-fused-bound-runs.csv').read_text())
            log = run.read('checks/video.log').decode().splitlines()
            self.assertEqual(list(checked_windows(log, source_windows()[0])), window_modes())
            rep = json.loads(run.read('checks/video.json'))
            ref = json.loads(previous.read('checks/video-0-hip.json'))
            self.assertEqual(logical_report(rep), logical_report(ref))
            ses = Path(tmp)/'video.ses'
            ses.write_bytes(previous.read('checks/video-0-hip.ses'))
            expected = session_hash(ses)
            ses.write_bytes(run.read('checks/video.ses'))
            self.assertEqual(session_hash(ses), expected)
            imported = json.loads(run.read('import.json'))
            self.assertEqual(imported.pop('kicad'), '10.0.8')
            self.assertEqual(imported, json.loads(previous.read('imports/video.json')))

    def test_native_fused_prefix_and_full_route(self):
        with (ZipFile(ROOT/'studypc-fused-bound.zip') as native,
              ZipFile(ROOT/'m5-fused-bound.zip') as portable, TemporaryDirectory() as directory):
            log = native.read('checks/video-0-hip.log').decode()
            self.assertEqual(log.splitlines().count('hr_prefix_device AMD Radeon RX 9070 XT gfx1201'), 1)
            self.assertEqual(list(checked_windows(log.splitlines(), source_windows()[0])), window_modes())
            rows = study(native.read, 'checks/video-0-hip.log')
            data = native.read('prefixes.csv')
            self.assertEqual(data, (ROOT/'studypc-fused-bound-runs.csv').read_bytes())
            for row, saved in zip(rows, csv.DictReader(data.decode().splitlines()), strict=True):
                self.assertEqual({k: str(v) for k, v in row.items()}, {k: saved[k] for k in row})
                largest = max(float(saved[f'round{i}_allowance_us']) for i in (1, 2, 3))
                self.assertGreater(float(saved['upload_us']), largest)
            golden = json.loads(portable.read('import.json'))
            self.assertEqual(golden.pop('kicad'), '10.0.8')
            self.assertEqual(json.loads(native.read('imports/checked.json')),
                             dict(kicad='10.0.8', matched_scalar=True, boards=[golden]))
            session = Path(directory)/'video.ses'
            session.write_bytes(native.read('checks/video-0-hip.ses'))
            self.assertEqual(session_hash(session), golden['session'])
            report = json.loads(native.read('checks/video-0-hip.json'))
            self.assertEqual(logical_report(report), logical_report(json.loads(portable.read('checks/video.json'))))
            trial = json.loads(native.read('route.json'))
            negotiation = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
            chance, = [p['seconds'] for p in report['phases'] if p['phase'] == 'second chance']
            self.assertEqual(trial['combined_s'], negotiation + chance)
            self.assertEqual(trial['whole_s'], json.loads(native.read('process.json'))['wall_ns'] / 1e9)

    def test_stale_bounds_and_fine_stage_are_rejected(self):
        with (ZipFile(ROOT/'m5-fused-bound.zip') as run,
              ZipFile(ROOT/'m4-forward-neighbor.zip') as oracle):
            log = run.read('checks/video.log').decode()
            call = next(c for c in ledger(log, 'hr_fused_bounds') if c[1]==0 and c[3]==1)
            stem = f'{call[0]}-0'
            packet = list(words(run.read('wire-'+stem+'.bin'))[call[2]:])
            scalar = words(oracle.read('tiles-'+stem+'.bin'))
            check_bounds(packet, scalar, [])
            fine = packet.copy()
            fine[10] = 2
            with self.assertRaisesRegex(ValueError, 'stage'):
                check_bounds(fine, scalar, [])
            packet[16+packet[8]:] = [0]*(len(packet)-16-packet[8])
            with self.assertRaisesRegex(ValueError, 'differs from scalar'):
                check_bounds(packet, scalar, [])

    def test_rekey_discards_the_unconsumed_prefix(self):
        from fused_bound_evidence import transition
        with ZipFile(ROOT/'m5-fused-bound-rekey.zip') as run:
            summary = json.loads(run.read('rekey.json'))
            self.assertEqual(transition(run.read), {k:v for k,v in summary.items() if k not in ('routes','expansions')})
            modes = ('scalar', 'fused')
            reports = [json.loads(run.read(m+'/checks/video.json')) for m in modes]
            self.assertEqual(logical_report(reports[0]), logical_report(reports[1]))
            self.assertEqual(reports[0]['expansions'], summary['expansions'])
            self.assertEqual(run.read('scalar/import.json'), run.read('fused/import.json'))
            with TemporaryDirectory() as tmp:
                for mode, report in zip(modes, reports):
                    session = Path(tmp)/'video.ses'
                    session.write_bytes(run.read(mode+'/checks/video.ses'))
                    imported = json.loads(run.read(mode+'/import.json'))
                    self.assertEqual(session_hash(session), imported['session'])
                    self.assertEqual(imported['new_violations'], 0)
                    n = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
                    s, = [p['seconds'] for p in report['phases'] if p['phase']=='second chance']
                    self.assertEqual(summary['routes'][mode]['combined_s'], n+s)
            def stale(name):
                data = run.read(name)
                if name=='fused/checks/video.log':
                    return data.replace(b'hr_transition_fine 19950 0 0 0', b'hr_transition_fine 19950 0 0 81')
                return data
            with self.assertRaisesRegex(ValueError, 'survived'):
                transition(stale)
