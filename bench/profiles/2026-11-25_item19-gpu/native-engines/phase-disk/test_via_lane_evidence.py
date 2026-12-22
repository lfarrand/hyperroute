# SPDX-License-Identifier: AGPL-3.0-or-later
import hashlib
import json
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import as_csv
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash
from via_lane_evidence import builds, phase_totals
from via_lane_release import prepare

ROOT = Path(__file__).resolve().parent


class ViaLaneTest(unittest.TestCase):
    def test_complete_routes(self):
        with (ZipFile(ROOT / 'm5-backward-via-lanes.zip') as run,
              ZipFile(ROOT.parent / 'unit-masks/m4-via-square-demand.zip') as scalar,
              ZipFile(ROOT / 'm4-corner-via-offers.zip') as trace,
              ZipFile(ROOT / 'studypc-span-refill.zip') as reference,
              TemporaryDirectory() as directory):
            demand = scalar.read('video.log').decode()
            modes = window_modes()
            ids = source_windows()[0]
            golden = json.loads(reference.read('imports/video.json'))
            report = logical_report(json.loads(reference.read('checks/video-0-hip.json')))
            for arm in ('audit', 'candidate', 'aligned'):
                prefix = arm + '/checks/video-0-metal'
                log = run.read(prefix + '.log').decode()
                self.assertIn('HyperRoute GPU metal on Apple M5 Max', log.splitlines())
                self.assertEqual(list(checked_windows(log.splitlines(), ids)), modes)
                rows = builds(log, demand, arm == 'audit')
                self.assertEqual(as_csv(rows), run.read('builds.csv').decode())
                self.assertEqual(phase_totals(rows), json.loads(run.read('totals.json')))
                self.assertEqual(logical_report(json.loads(run.read(prefix + '.json'))), report)
                path = Path(directory) / 'video.ses'
                path.write_bytes(run.read(prefix + '.ses'))
                self.assertEqual(session_hash(path), golden['session'])
                self.assertEqual(json.loads(run.read(arm + '/imports/checked.json')),
                                 dict(kicad='10.0.8', matched_scalar=True, boards=[golden]))
            order = json.loads(run.read('backward-order.json'))
            self.assertEqual(order['sha256'], json.loads(trace.read('counts.json'))['matched_corner_trace_sha256'])
            self.assertEqual(order['builds'], len(rows))
            self.assertEqual(order['bytes'], 272457200)

    def test_inconsistent_counts(self):
        line = 'hr_via_lanes\tendgame\t0 2 2 2 8 6 1 0 1 1 2 0 0 0 4'
        demand = 'via_square_demand 2 2 8'
        self.assertEqual(builds(line, demand, False)[0]['saved'], 2)
        with self.assertRaisesRegex(ValueError, 'demand differs'):
            builds(line, 'via_square_demand 2 2 7', False)
        with self.assertRaisesRegex(ValueError, 'inconsistent'):
            builds(line.replace('8 6', '8 9'), demand, False)

    def test_release_patch(self):
        with ZipFile(ROOT / 'via-lanes-release-stage.zip') as stage, TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / 'src/router_search.cpp'
            path.parent.mkdir()
            path.write_bytes(stage.read('base/src/router_search.cpp'))
            prepare(root)
            windows_source = path.read_text().replace('\n', '\r\n').encode()
            self.assertEqual(hashlib.sha256(windows_source).hexdigest().upper(),
                             stage.read('expected-source.sha256').decode().strip())
