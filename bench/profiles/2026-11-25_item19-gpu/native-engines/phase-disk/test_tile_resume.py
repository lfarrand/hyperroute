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
from test_backward_global import logical_report, session_hash
from tile_resume_evidence import ROOT, study, verify_handoff


class TileResume(unittest.TestCase):
    def test_all_refills_and_complete_route(self):
        with (ZipFile(ROOT/'m4-tile-resume.zip') as run, ZipFile(ROOT/'m4-long-patch-prefix.zip') as baseline,
              TemporaryDirectory() as tmp):
            pins = json.loads(run.read('archive-sha256.json'))
            self.assertCountEqual(run.namelist(),[*pins,'archive-sha256.json'])
            for name,digest in pins.items():
                self.assertEqual(sha256(run.read(name)).hexdigest(),digest,name)
            rows = study(run.read)
            self.assertEqual([r['additional'] for r in rows],[3,190,4,124,11])
            self.assertEqual([r['spatial_ceiling'] for r in rows],[17,190,4,124,11])
            self.assertEqual(as_csv(rows),run.read('prefixes.csv').decode())
            self.assertEqual(as_csv(rows),(ROOT/'tile-resume-runs.csv').read_text())
            settings = json.loads(run.read('live/checks/settings.json'))
            self.assertEqual(settings['router'],pins['live/image/hyperroute'])
            self.assertEqual(settings['module'],pins['live/image/hr_gpu_metal.so'])
            log = run.read('live/checks/video-0-metal.log').decode().splitlines()
            self.assertEqual(log.count('hr_patch_device Apple M4 Pro'),1)
            self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())

            def report(archive,prefix):
                return json.loads(archive.read(prefix+'/checks/video-0-metal.json'))

            candidate = report(run,'live')
            self.assertEqual(logical_report(candidate),logical_report(report(baseline,'oracle')))
            sessions = []
            for archive,prefix in [(run,'live'),(baseline,'oracle')]:
                file = Path(tmp)/(prefix+'.ses')
                file.write_bytes(archive.read(prefix+'/checks/video-0-metal.ses'))
                sessions.append(session_hash(file))
            self.assertEqual(*sessions)
            for name in ('video.json','checked.json'):
                self.assertEqual(json.loads(run.read('live/imports/'+name)),json.loads(baseline.read('oracle/imports/'+name)))
            negotiation=sum(p['seconds'] for p in candidate['phases'] if p['phase'].startswith('negotiate '))
            chance,=[p['seconds'] for p in candidate['phases'] if p['phase']=='second chance']
            whole=json.loads(run.read('process.json'))['wall_ns']/1e9
            self.assertEqual(json.loads(run.read('route.json')),dict(negotiation_s=negotiation,second_chance_s=chance,
                             combined_s=negotiation+chance,router_s=candidate['seconds'],whole_s=whole))

    def test_checkpoint_preserves_duplicate_keys_and_cache(self):
        heap = [3,3,9]
        saved = [0,3,1,1,3,0,3,0,3,0,9,0]
        verify_handoff(saved,heap,1)
        for invalid,valid in [(saved[:-2]+[3,0],1),(saved,0)]:
            with self.assertRaisesRegex(ValueError,'retained queue or cache'):
                verify_handoff(invalid,heap,valid)

    def test_wrong_promoted_origin(self):
        with ZipFile(ROOT/'m4-tile-resume.zip') as run:
            def shifted(name):
                data=run.read(name)
                if name=='tiles-17545-0.promotion':
                    return bytes([data[0]^8])+data[1:]
                return data
            with self.assertRaisesRegex(ValueError,'actual exterior minimum'):
                study(shifted)
