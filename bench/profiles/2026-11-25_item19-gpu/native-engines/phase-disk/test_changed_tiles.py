# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from changed_tiles_evidence import study
from changed_tiles_study import ROOT, prepare
from clock_modes import window_modes
from corner_batch_bound import as_csv
from forward_residuals_evidence import per_handoff_margin
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash


class ChangedTiles(unittest.TestCase):
    def test_committed_snapshots_and_uploads(self):
        with ZipFile(ROOT/'m4-forward-changed-tiles.zip') as a:
            rows=study(a.read)
            self.assertEqual(as_csv(rows), a.read('prefixes.csv').decode())
            self.assertEqual(as_csv(rows), (ROOT/'forward-changed-tiles-runs.csv').read_text())
            self.assertEqual(len(rows),24)
            self.assertTrue(all(r['mode']==2 for r in rows if r['part']))
            margins=per_handoff_margin(rows,json.loads(a.read('held-budget.json')))
            self.assertEqual(as_csv(margins),a.read('margins.csv').decode())

    def test_build_pins_and_complete_route(self):
        with (ZipFile(ROOT/'m4-forward-changed-tiles.zip') as a, ZipFile(ROOT/'m4-forward-neighbor.zip') as base,
              TemporaryDirectory() as temp):
            src=Path(temp)
            pins=json.loads(a.read('archive-sha256.json'))
            self.assertCountEqual(a.namelist(),[*pins,'archive-sha256.json'])
            for n,h in pins.items():
                self.assertEqual(sha256(a.read(n)).hexdigest(),h,n)
            for name in ('patch_live.mm','forward_vectors.hpp','forward_vectors_decode.hpp','router_search.cpp'):
                (src/name).write_bytes(base.read('live/source/src/'+name))
            prepare(src)
            for f in src.iterdir():
                self.assertEqual(f.read_bytes(),a.read('live/source/src/'+f.name))
            for n in ('live/imports/video.json','live/imports/checked.json'):
                self.assertEqual(json.loads(a.read(n)),json.loads(base.read(n)))
            session=src/'video.ses'
            session.write_bytes(a.read('live/checks/video-0-metal.ses'))
            self.assertEqual(session_hash(session),json.loads(a.read('live/imports/video.json'))['session'])
            name='live/checks/video-0-metal.json'
            report=json.loads(a.read(name))
            self.assertEqual(logical_report(report),logical_report(json.loads(base.read(name))))
            lines=a.read('live/checks/video-0-metal.log').decode().splitlines()
            self.assertEqual(lines.count('hr_patch_device Apple M4 Pro'),1)
            self.assertEqual(list(checked_windows(lines,source_windows()[0])),window_modes())
            n=sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
            s,=[p['seconds'] for p in report['phases'] if p['phase']=='second chance']
            self.assertEqual(json.loads(a.read('route.json')),dict(negotiation_s=n,second_chance_s=s,combined_s=n+s,
                router_s=report['seconds'],whole_s=json.loads(a.read('process.json'))['wall_ns']/1e9))
