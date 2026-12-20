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
from handoff_budget import source_windows
from mode_coverage import checked_windows
from node_access import selected_windows
from rank_refill_evidence import ROOT, study
from refill_entry_sample import selection
from test_backward_global import logical_report, session_hash


class RankedRefills(unittest.TestCase):
    def test_fresh_stratified_entries_and_all_outcomes(self):
        samples = selection()
        prior = {w['ordinal'] for holdout in (False, True) for w in selected_windows(holdout)}
        self.assertTrue(prior.isdisjoint(s['ordinal'] for s in samples))
        self.assertEqual(len(set(s['ordinal'] for s in samples)), 24)
        for phase, pool in [('negotiation', 6267), ('second chance', 345)]:
            entries = [s for s in samples if s['phase'] == phase]
            self.assertEqual([s['rank'] for s in entries], [(2*i+1)*pool//24 for i in range(12)])
            self.assertEqual({s['pool'] for s in entries}, {pool})
        with ZipFile(ROOT/'m4-rank-refills.zip') as archive:
            rows = study(archive.read)
            self.assertEqual(as_csv(rows), archive.read('rank-refill-runs.csv').decode())
            self.assertEqual(as_csv(rows), (ROOT/'rank-refill-runs.csv').read_text())
            for group, expected in [(rows[:12], (3, 2689, 17)), (rows[12:], (4, 4237, 562))]:
                self.assertEqual(tuple(sum(row[k] for row in group)
                                       for k in ('resumed', 'initial', 'additional')), expected)

    def test_reopen_both_full_routes_and_downloads(self):
        with (ZipFile(ROOT/'m4-rank-refills.zip') as archive, ZipFile(ROOT/'m4-long-patch-prefix.zip') as base,
              TemporaryDirectory() as tmp):
            pins = json.loads(archive.read('archive-sha256.json'))
            self.assertCountEqual(archive.namelist(), [*pins, 'archive-sha256.json'])
            for name, digest in pins.items():
                self.assertEqual(sha256(archive.read(name)).hexdigest(), digest, name)
            trials = list(csv.DictReader(archive.read('routes.csv').decode().splitlines()))
            self.assertEqual([t['arm'] for t in trials], ['oracle', 'live'])
            ses = Path(tmp)/'video.ses'
            ses.write_bytes(base.read('oracle/checks/video-0-metal.ses'))
            scalar = session_hash(ses)
            reference = json.loads(base.read('oracle/checks/video-0-metal.json'))
            for trial in trials:
                arm = trial['arm']
                path = arm+'/live'
                get = lambda n: json.loads(archive.read(path+'/'+n))
                for row in archive.read(arm+'/download-pins.txt').decode().splitlines():
                    digest, name = row.split(maxsplit=1)
                    self.assertEqual(pins[arm+'/'+name], digest)
                settings = get('checks/settings.json')
                self.assertEqual(settings['router'], pins[path+'/image/hyperroute'])
                self.assertEqual(settings['module'], pins[path+'/image/hr_gpu_metal.so'])
                log = archive.read(path+'/checks/video-0-metal.log').decode().splitlines()
                self.assertIn('HyperRoute GPU metal on Apple M4 Pro', log)
                self.assertEqual(log.count('hr_patch_device Apple M4 Pro'), int(arm=='live'))
                self.assertEqual(list(checked_windows(log, source_windows()[0])), window_modes())
                report = get('checks/video-0-metal.json')
                self.assertEqual(logical_report(report), logical_report(reference))
                ses.write_bytes(archive.read(path+'/checks/video-0-metal.ses'))
                self.assertEqual(session_hash(ses), scalar)
                for name in ('video.json', 'checked.json'):
                    self.assertEqual(get('imports/'+name), json.loads(base.read('oracle/imports/'+name)))
                n = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
                s, = [p['seconds'] for p in report['phases'] if p['phase']=='second chance']
                whole = json.loads(archive.read(arm+'/process.json'))['wall_ns']/1e9
                self.assertEqual([float(trial[k]) for k in ('negotiation_s','second_chance_s','combined_s','whole_s')],
                                 [n,s,n+s,whole])

    def test_one_pop_refill_requires_unchanged_scalar_answer(self):
        with ZipFile(ROOT/'m4-rank-refills.zip') as archive:
            def corrupt(name):
                data = archive.read(name)
                if name=='live/tiles-12133-0.device':
                    return data[:-1]+bytes([data[-1]^1])
                return data
            with self.assertRaisesRegex(ValueError, 'independent CPU answers'):
                study(corrupt)
