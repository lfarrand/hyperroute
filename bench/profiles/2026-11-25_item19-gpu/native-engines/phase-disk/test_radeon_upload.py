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
from radeon_upload_evidence import ROOT, study
from test_backward_global import logical_report, session_hash


class RadeonUpload(unittest.TestCase):
    def test_measured_inputs_clocks_and_full_route(self):
        with (ZipFile(ROOT/'studypc-border-decode.zip') as run, ZipFile(ROOT/'m4-rank-refills.zip') as scalar,
              TemporaryDirectory() as tmp):
            pins = json.loads(run.read('archive-sha256.json'))
            self.assertCountEqual(run.namelist(),[*pins,'archive-sha256.json'])
            for name,digest in pins.items():
                self.assertEqual(sha256(run.read(name)).hexdigest(),digest,name)
            rows = study(run.read)
            self.assertEqual(len(rows),24)
            self.assertEqual(as_csv(rows),run.read('entries.csv').decode())
            self.assertEqual(as_csv(rows),(ROOT/'studypc-border-decode-runs.csv').read_text())
            for r in rows:
                self.assertGreater(r['submit_through_sync_ns'],0)
                self.assertEqual(r['event_negative'],min(r['h2d_event_ns'],r['decode_event_ns'])<0)
            log = run.read('checks/video-0-hip.log').decode().splitlines()
            self.assertIn('HyperRoute GPU hip on AMD Radeon RX 9070 XT',log)
            self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())
            report = json.loads(run.read('checks/video-0-hip.json'))
            self.assertEqual(logical_report(report),logical_report(json.loads(scalar.read('oracle/live/checks/video-0-metal.json'))))
            ses = Path(tmp)/'video.ses'
            ses.write_bytes(scalar.read('oracle/live/checks/video-0-metal.ses'))
            canonical = session_hash(ses)
            ses.write_bytes(run.read('checks/video-0-hip.ses'))
            self.assertEqual(session_hash(ses),canonical)
            self.assertEqual(json.loads(run.read('imports/checked.json')),json.loads(scalar.read('oracle/live/imports/checked.json')))
            route, = csv.DictReader(run.read('routes.csv').decode().splitlines())
            n = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
            s, = [p['seconds'] for p in report['phases'] if p['phase']=='second chance']
            wall = json.loads(run.read('process.json'))['wall_ns']/1e9
            self.assertEqual([float(route[k]) for k in ('negotiation_s','second_chance_s','combined_s','whole_s')],[n,s,n+s,wall])

    def test_parent_readback_is_checked(self):
        with ZipFile(ROOT/'studypc-border-decode.zip') as run:
            def stale(name):
                data = run.read(name)
                if name=='download-pins.json':
                    pins = json.loads(data)
                    pins['tiles-980-0.link-audit'] = '0'*64
                    return json.dumps(pins).encode()
                return data
            with self.assertRaisesRegex(ValueError,'readback differs'):
                study(stale)
