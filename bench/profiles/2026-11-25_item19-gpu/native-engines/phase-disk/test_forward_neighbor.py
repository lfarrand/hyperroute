# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import as_csv
from forward_neighbor_evidence import study
from forward_neighbor_study import ROOT, START, prepare
from forward_residuals_evidence import per_handoff_margin
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash


class NeighborHandoffs(unittest.TestCase):
    def test_every_handoff_and_cold_comparison(self):
        with ZipFile(ROOT/'m4-forward-neighbor.zip') as a:
            rows = study(a.read)
            self.assertEqual(as_csv(rows), a.read('prefixes.csv').decode())
            self.assertEqual(as_csv(rows), (ROOT/'forward-neighbor-runs.csv').read_text())
            self.assertEqual(len(rows),24)
            for first,second in zip(rows[::2],rows[1::2],strict=True):
                self.assertEqual(first['start'],START)
                self.assertEqual(first['input_bytes'],first['cold_bytes'])
                self.assertEqual(second['start'],START+first['committed']+1)
                self.assertEqual(second['retained_input_bytes'], first['input_bytes'])
            margins=per_handoff_margin(rows,json.loads(a.read('held-budget.json')))
            self.assertEqual(as_csv(margins),a.read('margins.csv').decode())

    def test_sources_session_and_report(self):
        with (ZipFile(ROOT/'m4-forward-neighbor.zip') as a, ZipFile(ROOT/'m4-forward-residuals.zip') as base,
              TemporaryDirectory() as temp):
            src = Path(temp)
            pins = json.loads(a.read('archive-sha256.json'))
            self.assertCountEqual(a.namelist(),[*pins,'archive-sha256.json'])
            for name,h in pins.items():
                self.assertEqual(sha256(a.read(name)).hexdigest(),h,name)
            names = ['router_search.cpp','patch_kernel.hpp','patch_live.mm','forward_vectors.hpp','forward_vectors_decode.hpp']
            with ZipFile(ROOT/'m4-current-labels.zip') as labels:
                for name in names:
                    path='live/source/src/'+name
                    (src/name).write_bytes((labels if name=='patch_kernel.hpp' else base).read(path))
            prepare(src)
            for name in names:
                self.assertEqual((src/name).read_bytes(),a.read('live/source/src/'+name))
            for name in ('live/imports/video.json','live/imports/checked.json'):
                self.assertEqual(json.loads(a.read(name)),json.loads(base.read(name)))
            session=src/'video.ses'
            session.write_bytes(a.read('live/checks/video-0-metal.ses'))
            self.assertEqual(session_hash(session),json.loads(a.read('live/imports/video.json'))['session'])
            name='live/checks/video-0-metal.json'
            report=json.loads(a.read(name))
            self.assertEqual(logical_report(report),logical_report(json.loads(base.read(name))))
            log=a.read('live/checks/video-0-metal.log').decode().splitlines()
            self.assertEqual(log.count('hr_patch_device Apple M4 Pro'),1)
            self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())
            n=sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
            s,=[p['seconds'] for p in report['phases'] if p['phase']=='second chance']
            self.assertEqual(json.loads(a.read('route.json')),dict(negotiation_s=n,second_chance_s=s,
                             combined_s=n+s,router_s=report['seconds'],whole_s=json.loads(a.read('process.json'))['wall_ns']/1e9))

    def test_committed_fields_through_the_fallback(self):
        from neighbor_committed_fields import study as replay
        with ZipFile(ROOT/'m4-forward-neighbor.zip') as a:
            rows = replay(a.read)
            self.assertEqual(as_csv(rows),(ROOT/'forward-neighbor-changes.csv').read_text())
            self.assertEqual(len(rows),12)
            self.assertTrue(all(r['after_cpu_different_words']==0 for r in rows))
            self.assertTrue(all(r['common_words']>0 for r in rows))
