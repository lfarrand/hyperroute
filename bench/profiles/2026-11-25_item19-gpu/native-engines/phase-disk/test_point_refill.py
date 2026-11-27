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
from point_refill_evidence import ROOT, study
from test_backward_global import logical_report, session_hash


class PointRefill(unittest.TestCase):
    def test_all_clean_faults_and_cropped_packets(self):
        with ZipFile(ROOT/'m4-point-refill.zip') as run:
            rows = study(run.read)
            self.assertEqual(len(rows), 7)
            self.assertEqual(as_csv(rows), run.read('point-refill-runs.csv').decode())
            self.assertEqual(as_csv(rows), (ROOT/'point-refill-runs.csv').read_text())
            longest = max(rows, key=lambda r: r['wide_additional'])
            self.assertEqual((longest['wide_tile_pops'], longest['wide_distinct_tile_cells'],
                              longest['wide_core_pops']), (13, 10, 386))
            for row in rows:
                self.assertEqual(row['wide_additional'], row['wide_core_pops'] + row['wide_tile_pops'])
                self.assertEqual(row['decode_audit_bytes'], 4*(2 + 9*(6+4*9)))
                self.assertLess(row['packed_bytes'], row['wide_input_bytes'])

    def test_reject_changed_readback(self):
        with ZipFile(ROOT/'m4-point-refill.zip') as run:
            def corrupt(name):
                data = run.read(name)
                if name == 'tiles-2592-0.decoded':
                    return data[:-1] + bytes([data[-1]^1])
                return data
            with self.assertRaisesRegex(ValueError, 'decoded tile'):
                study(corrupt)

    def check_complete_route(self, name):
        with (ZipFile(ROOT/name) as run, ZipFile(ROOT/'m4-rank-refills.zip') as reference,
              TemporaryDirectory() as tmp):
            pins = json.loads(run.read('archive-sha256.json'))
            self.assertCountEqual(run.namelist(), [*pins, 'archive-sha256.json'])
            for name, digest in pins.items():
                self.assertEqual(sha256(run.read(name)).hexdigest(), digest, name)
            shared = json.loads(run.read('shared-files.json'))
            for line in run.read('download-pins.txt').decode().splitlines():
                digest, name = line.split(maxsplit=1)
                self.assertEqual(digest, (shared if name in shared else pins)[name])
            path = 'live/checks/video-0-metal'
            log = run.read(path+'.log').decode().splitlines()
            self.assertIn('HyperRoute GPU metal on Apple M4 Pro', log)
            self.assertEqual(log.count('hr_patch_device Apple M4 Pro'), 1)
            self.assertEqual(list(checked_windows(log, source_windows()[0])), window_modes())
            rep = json.loads(run.read(path+'.json'))
            scalar = json.loads(reference.read('oracle/'+path+'.json'))
            self.assertEqual(logical_report(rep), logical_report(scalar))
            f = Path(tmp)/'video.ses'
            f.write_bytes(run.read(path+'.ses'))
            session = session_hash(f)
            f.write_bytes(reference.read('oracle/'+path+'.ses'))
            self.assertEqual(session, session_hash(f))
            for name in ('video.json', 'checked.json'):
                self.assertEqual(json.loads(run.read('live/imports/'+name)),
                                 json.loads(reference.read('oracle/live/imports/'+name)))
            settings = json.loads(run.read('live/checks/settings.json'))
            self.assertEqual(settings['router'], pins['live/image/hyperroute'])
            self.assertEqual(settings['module'], pins['live/image/hr_gpu_metal.so'])
            n = sum(p['seconds'] for p in rep['phases'] if p['phase'].startswith('negotiate '))
            s, = [p['seconds'] for p in rep['phases'] if p['phase']=='second chance']
            whole = json.loads(run.read('process.json'))['wall_ns']/1e9
            trial, = csv.DictReader(run.read('routes.csv').decode().splitlines())
            self.assertEqual([float(trial[k]) for k in ('negotiation_s','second_chance_s','combined_s','whole_s')],
                             [n,s,n+s,whole])


    def test_point_route_and_inputs(self):
        self.check_complete_route('m4-point-refill.zip')

    def test_forecast_route_and_inputs(self):
        self.check_complete_route('m4-forecast-tile.zip')

    def test_field_dictionary_route_and_inputs(self):
        self.check_complete_route('m4-field-arena.zip')
