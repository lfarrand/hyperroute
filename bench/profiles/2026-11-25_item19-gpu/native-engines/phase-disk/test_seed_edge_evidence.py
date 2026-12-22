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
from direct_refill_evidence import ROOT
from handoff_budget import source_windows
from mode_coverage import checked_windows
from seed_edge_evidence import study, verify_edges
from test_backward_global import logical_report, session_hash


class SeedEdgeTest(unittest.TestCase):
    def test_cut_at_first_denied_edge(self):
        rows = [[10], [20], [30]]
        masks = [1, 6, 255]
        scalar = {1: [[10, 0, 0, 1]], 2: [[20, 1, 1, 1], [20, 2, 1, 0], [20, 5, 0, 0]]}
        observed = [[1, *scalar[1][0]], [2, *scalar[2][0]], [2, *scalar[2][1]]]
        self.assertEqual(verify_edges(rows, masks, 1, scalar, observed), (2, 3))
        with self.assertRaisesRegex(ValueError, 'denied edge'):
            verify_edges(rows, masks, 2, scalar, observed)
        with self.assertRaisesRegex(ValueError, 'missing denial'):
            verify_edges(rows, [1, 2, 255], 1, scalar, observed)
        with self.assertRaisesRegex(ValueError, 'trace'):
            verify_edges(rows, masks, 1, scalar, observed[:-1])
        with self.assertRaisesRegex(ValueError, 'differs from scalar'):
            verify_edges(rows, [1, 4, 255], 1, scalar, observed)

    def test_complete_routes_and_proposals(self):
        with (ZipFile(ROOT/'m5-seed-edge-demand.zip') as run,
              ZipFile(ROOT/'m5-cold-seed-tiles.zip') as prior, TemporaryDirectory() as tmp):
            pins = json.loads(run.read('archive-sha256.json'))
            self.assertCountEqual(run.namelist(), [*pins, 'archive-sha256.json'])
            for name, expected in pins.items():
                self.assertEqual(sha256(run.read(name)).hexdigest(), expected, name)
            rows = study(run.read)
            self.assertEqual(as_csv(rows), run.read('entries.csv').decode())
            self.assertEqual(len(rows), 48)
            times = list(csv.DictReader(run.read('routes.csv').decode().splitlines()))
            modes = window_modes()
            ordered = source_windows()[0]
            for arm, row in zip(('scalar', 'full', 'ring'), times, strict=True):
                self.assertEqual(row['arm'], arm)
                report = json.loads(run.read(arm+'/checks/video.json'))
                self.assertEqual(logical_report(report), logical_report(json.loads(prior.read(arm+'/checks/video.json'))))
                log = run.read(arm+'/checks/video.log').decode().splitlines()
                self.assertEqual(list(checked_windows(log, ordered)), modes)
                self.assertEqual('HyperRoute GPU metal on Apple M5 Max' in log, arm == 'scalar')
                imported = json.loads(run.read(arm+'/import.json'))
                self.assertEqual(imported, json.loads(prior.read(arm+'/import.json')))
                ses = Path(tmp)/'video.ses'
                ses.write_bytes(run.read(arm+'/checks/video.ses'))
                self.assertEqual(session_hash(ses), imported['session'])
                neg = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
                chance, = [p['seconds'] for p in report['phases'] if p['phase'] == 'second chance']
                self.assertEqual(float(row['combined_s']), neg + chance)
