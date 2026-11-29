# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import as_csv
from forward_residuals_evidence import ROOT, U32, per_handoff_margin, restore_parent, study, unpack
from forward_residuals_study import prepare
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash


class ResidualFields(unittest.TestCase):
    def test_sparse_masks_and_zero_width(self):
        values, length = unpack([12, 0, 1, 1<<31], 0, 17)
        self.assertEqual((values, length), ((12,)+(0,)*62+(12,), 4))
        values, length = unpack([1, 32, 2, 1, 0xfffffffe, 0], 0, 17)
        self.assertEqual((values[1], values[32], length), (U32, 1, 6))
        with self.assertRaises(ValueError):
            unpack([2,32,2,0,U32], 0, 17)
        with self.assertRaises(ValueError):
            unpack([1,1,1,0,2], 0, 17)

    def test_parent_sentinel_and_left_neighbor(self):
        for node in (0,1,42,2**31-1):
            self.assertEqual(restore_parent(U32,node), U32)
            self.assertEqual(restore_parent(U32-node,node), (node-1)&U32)
            self.assertEqual(restore_parent(0,node), node)

    def test_each_transfer_and_calculated_margin(self):
        with ZipFile(ROOT/'m4-forward-residuals.zip') as a:
            rows=study(a.read,a.read('live/checks/video-0-metal.log').decode())
            self.assertEqual(as_csv(rows), a.read('prefixes.csv').decode())
            self.assertEqual(as_csv(rows), (ROOT/'forward-residuals-runs.csv').read_text())
            margins=per_handoff_margin(rows,json.loads(a.read('held-budget.json')))
            self.assertEqual(len(margins), 108)
            self.assertEqual(as_csv(margins), a.read('margins.csv').decode())

    def test_build_and_complete_route(self):
        with (ZipFile(ROOT/'m4-forward-residuals.zip') as a, ZipFile(ROOT/'m4-forward-vectors.zip') as old,
              TemporaryDirectory() as directory):
            pins=json.loads(a.read('archive-sha256.json'))
            self.assertCountEqual(a.namelist(), [*pins,'archive-sha256.json'])
            for name, digest in pins.items():
                self.assertEqual(sha256(a.read(name)).hexdigest(),digest,name)
            src=Path(directory)
            for name in ('forward_vectors.hpp','forward_vectors_decode.hpp','patch_live.mm','router_search.cpp'):
                (src/name).write_bytes(old.read('live/source/src/'+name))
            prepare(src)
            for f in src.iterdir():
                self.assertEqual(f.read_bytes(),a.read('live/source/src/'+f.name))
            session=src/'video.ses'
            session.write_bytes(a.read('live/checks/video-0-metal.ses'))
            self.assertEqual(session_hash(session),json.loads(a.read('live/imports/video.json'))['session'])
            for name in ('live/imports/video.json','live/imports/checked.json'):
                self.assertEqual(json.loads(a.read(name)),json.loads(old.read(name)))
            name='live/checks/video-0-metal.json'
            report=json.loads(a.read(name))
            self.assertEqual(logical_report(report),logical_report(json.loads(old.read(name))))
            lines=a.read('live/checks/video-0-metal.log').decode().splitlines()
            self.assertEqual(lines.count('hr_patch_device Apple M4 Pro'),1)
            self.assertEqual(list(checked_windows(lines,source_windows()[0])),window_modes())
            n=sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
            s,=[p['seconds'] for p in report['phases'] if p['phase']=='second chance']
            self.assertEqual(json.loads(a.read('route.json')),dict(negotiation_s=n,second_chance_s=s,
                combined_s=n+s,router_s=report['seconds'],whole_s=json.loads(a.read('process.json'))['wall_ns']/1e9))

    def test_single_change_encoders(self):
        from forward_residuals_ablation import study as isolate
        with ZipFile(ROOT/'m4-forward-residuals.zip') as a:
            rows=isolate(a.read('live/source/src/forward_vectors.hpp').decode())
            self.assertEqual(len(rows),72)
            self.assertEqual(as_csv(rows),a.read('ablation.csv').decode())
