# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
import json
import struct
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from hashlib import sha256
from zipfile import ZipFile

from occupancy_atlas_evidence import ROOT, run_packet, study
from corner_batch_bound import as_csv
from clock_modes import window_modes
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash


class OccupancyAtlas(unittest.TestCase):
    def test_complete_m4_capture(self):
        with ZipFile(ROOT/'m4-occupancy-atlas.zip') as archive:
            pins = json.loads(archive.read('archive-sha256.json'))
            self.assertEqual(set(archive.namelist()),set(pins)|{'archive-sha256.json'})
            for name,digest in pins.items():
                self.assertEqual(sha256(archive.read(name)).hexdigest(),digest,name)
            rows = study(archive.read)
            self.assertEqual(as_csv(rows),archive.read('occupancy-atlas-runs.csv').decode())
            self.assertEqual(as_csv(rows),(ROOT/'occupancy-atlas-runs.csv').read_text())
            self.assertEqual(len(rows),24)
            route, = csv.DictReader(archive.read('routes.csv').decode().splitlines())
            report = json.loads(archive.read('live/checks/video-0-metal.json'))
            n = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
            s, = [p['seconds'] for p in report['phases'] if p['phase']=='second chance']
            whole = json.loads(archive.read('process.json'))['wall_ns']/1e9
            self.assertEqual([float(route[k]) for k in ('negotiation_s','second_chance_s','combined_s','whole_s')],
                             [n,s,n+s,whole])
            log = archive.read('live/checks/video-0-metal.log').decode().splitlines()
            self.assertIn('HyperRoute GPU metal on Apple M4 Pro',log)
            self.assertEqual(sum(line.startswith('hr_atlas_device Apple M4 Pro ') for line in log),1)
            self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())
            with ZipFile(ROOT/'m4-rank-refills.zip') as scalar, TemporaryDirectory() as tmp:
                path = Path(tmp)/'video.ses'
                path.write_bytes(scalar.read('oracle/live/checks/video-0-metal.ses'))
                canonical = session_hash(path)
                path.write_bytes(archive.read('live/checks/video-0-metal.ses'))
                self.assertEqual(session_hash(path),canonical)
                baseline = json.loads(scalar.read('oracle/live/checks/video-0-metal.json'))
                self.assertEqual(logical_report(report),logical_report(baseline))
                for name in ('video.json','checked.json'):
                    self.assertEqual(json.loads(archive.read('live/imports/'+name)),
                                     json.loads(scalar.read('oracle/live/imports/'+name)))

    def test_empty_wrap_and_release_in_run_encoding(self):
        self.assertEqual(run_packet([]),b'')
        changes = [(100+i,0) for i in range(257)]+[(357,21),(359,21)]
        expected = [((255<<24)|100,0),(356,0),(357,21),(359,21)]
        self.assertEqual(list(struct.iter_unpack('<II',run_packet(reversed(changes)))),expected)
        with self.assertRaisesRegex(ValueError,'address exceeded'):
            run_packet([(1<<24,1)])

    def test_changing_an_update_breaks_device_replay(self):
        with ZipFile(ROOT/'m4-occupancy-atlas.zip') as archive:
            name = 'tiles-980-0.changes'
            data = archive.read(name)
            bad = bytearray(data)
            bad[4] ^= 1
            pins = archive.read('download-pins.txt').replace(sha256(data).hexdigest().encode()+b'  '+name.encode(),
                                                            sha256(bad).hexdigest().encode()+b'  '+name.encode())
            def altered(path):
                if path==name:
                    return bad
                if path=='download-pins.txt':
                    return pins
                return archive.read(path)
            with self.assertRaisesRegex(ValueError,'snapshot and writes disagree'):
                study(altered)
