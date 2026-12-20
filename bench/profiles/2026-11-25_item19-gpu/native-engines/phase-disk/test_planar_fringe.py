# SPDX-License-Identifier: AGPL-3.0-or-later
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
from planar_fringe_evidence import ROOT, calibration_radius, layout, study
from patch_frontier_evidence import words
from test_backward_global import logical_report, session_hash


class PlanarFringe(unittest.TestCase):
    def test_packets_sessions_reports_and_imports(self):
        with ZipFile(ROOT/'m4-long-patch-prefix.zip') as scalar, TemporaryDirectory() as tmp:
            oracle = Path(tmp)/'oracle.ses'
            oracle.write_bytes(scalar.read('oracle/checks/video-0-metal.ses'))
            for name in ('planar-fringe','planar-fringe-entry'):
                with self.subTest(name=name), ZipFile(ROOT/f'm4-{name}.zip') as run:
                    hashes = json.loads(run.read('archive-sha256.json'))
                    self.assertCountEqual(run.namelist(),[*hashes,'archive-sha256.json'])
                    for n,h in hashes.items():
                        self.assertEqual(sha256(run.read(n)).hexdigest(),h,n)
                    rows = study(run.read, entry=name.endswith('-entry'))
                    self.assertEqual([r['committed'] for r in rows],[436,456,340,232,360])
                    self.assertEqual(as_csv(rows),run.read('prefixes.csv').decode())
                    self.assertEqual(as_csv(rows),(ROOT/f'{name}-runs.csv').read_text())
                    report = json.loads(run.read('live/checks/video-0-metal.json'))
                    self.assertEqual(logical_report(report),logical_report(json.loads(scalar.read('oracle/checks/video-0-metal.json'))))
                    session = Path(tmp)/'candidate.ses'
                    session.write_bytes(run.read('live/checks/video-0-metal.ses'))
                    self.assertEqual(session_hash(session),session_hash(oracle))
                    for f in ('video.json','checked.json'):
                        self.assertEqual(json.loads(run.read('live/imports/'+f)),json.loads(scalar.read('oracle/imports/'+f)))
                    log = run.read('live/checks/video-0-metal.log').decode().splitlines()
                    self.assertEqual(log.count('hr_patch_device Apple M4 Pro'),1)
                    self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())
                    settings = json.loads(run.read('live/checks/settings.json'))
                    self.assertEqual(settings['router'],hashes['live/image/hyperroute'])
                    self.assertEqual(settings['module'],hashes['live/image/hr_gpu_metal.so'])
                    n=sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
                    c,=[p['seconds'] for p in report['phases'] if p['phase']=='second chance']
                    whole=json.loads(run.read('process.json'))['wall_ns']/1e9
                    self.assertEqual(json.loads(run.read('route.json')),dict(negotiation_s=n,second_chance_s=c,
                                     combined_s=n+c,router_s=report['seconds'],whole_s=whole))


    def test_calibration_and_invalid_directory(self):
        with ZipFile(ROOT/'m4-planar-fringe.zip') as full, ZipFile(ROOT/'m4-patch-occupancy-halo.zip') as halo:
            self.assertEqual(calibration_radius(full,halo),16)
            raw=words(halo.read('tiles-20355-0.bin'))
            packet=list(words(full.read('tiles-20355-0.fringe')))
            packet[4]+=1
            with self.assertRaisesRegex(ValueError,'layer directory'):
                layout(raw,packet)

    def test_wrong_direction_mask(self):
        with ZipFile(ROOT/'m4-planar-fringe.zip') as full:
            def read(name):
                data=full.read(name)
                if name=='tiles-17545-0.directions':
                    return bytes([data[0]^1])+data[1:]
                return data
            with self.assertRaisesRegex(ValueError,'access mask'):
                study(read)
