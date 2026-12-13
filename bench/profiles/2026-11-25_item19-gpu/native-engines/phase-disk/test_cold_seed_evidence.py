# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
from hashlib import sha256
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from cold_seed_evidence import probe_rows, seed_directory, study
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import session_hash, logical_report


class ColdSeedTest(unittest.TestCase):
    def test_first_handoffs_and_complete_routes(self):
        with (ZipFile(ROOT/'m5-cold-seed-tiles.zip') as run,
              ZipFile(ROOT/'studypc-fused-bound.zip') as reference, TemporaryDirectory() as tmp):
            pins = json.loads(run.read('archive-sha256.json'))
            self.assertCountEqual(run.namelist(), [*pins, 'archive-sha256.json'])
            for name, digest in pins.items():
                self.assertEqual(sha256(run.read(name)).hexdigest(), digest, name)
            rows = study(run.read)
            self.assertEqual(as_csv(rows), run.read('entries.csv').decode())
            self.assertEqual(len(rows), 48)
            self.assertEqual({(r['pops'], r['stop'], r['first_terminal']) for r in rows}, {(0, 3, 1)})
            windows = window_modes()
            imported, = json.loads(reference.read('imports/checked.json'))['boards']
            report = logical_report(json.loads(reference.read('checks/video-0-hip.json')))
            times = list(csv.DictReader(run.read('routes.csv').decode().splitlines()))
            for arm, row in zip(('scalar', 'full', 'ring'), times, strict=True):
                self.assertEqual(arm, row['arm'])
                raw = json.loads(run.read(arm + '/checks/video.json'))
                self.assertEqual(logical_report(raw), report)
                log = run.read(arm + '/checks/video.log').decode().splitlines()
                self.assertEqual(list(checked_windows(log, source_windows()[0])), windows)
                self.assertEqual('HyperRoute GPU metal on Apple M5 Max' in log, arm == 'scalar')
                self.assertEqual(json.loads(run.read(arm + '/import.json')), dict(kicad='10.0.8', **imported))
                ses = Path(tmp)/'video.ses'
                ses.write_bytes(run.read(arm + '/checks/video.ses'))
                self.assertEqual(session_hash(ses), imported['session'])
                neg = sum(p['seconds'] for p in raw['phases'] if p['phase'].startswith('negotiate '))
                chance, = [p['seconds'] for p in raw['phases'] if p['phase'] == 'second chance']
                self.assertEqual(float(row['combined_s']), neg + chance)
                process = json.loads(run.read(arm + '/process.json'))
                self.assertEqual(float(row['whole_s']), process['wall_ns']/1e9)

    def test_ring_at_grid_edge_and_invalid_inputs(self):
        packet = [0]*30
        packet[3:6] = [32, 24, 4]
        packet[26] = 2
        packet.extend([0, 50, 32*24, 51])
        self.assertEqual(seed_directory(packet, True), ([0], (0, 1, 4)))
        self.assertEqual(seed_directory(packet, False), ([0], tuple(range(12))))
        for bad in (packet[:29], packet[:-1], packet[:30] + [32*24*4, 0, 0, 0]):
            with self.assertRaises(ValueError):
                seed_directory(bad, True)
        for invalid in (12, 2):
            with self.assertRaisesRegex(ValueError, 'probe'):
                probe_rows(struct.pack('<II', invalid, 0))
