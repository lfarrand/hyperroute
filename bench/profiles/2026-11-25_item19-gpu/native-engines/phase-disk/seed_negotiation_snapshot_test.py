# SPDX-License-Identifier: AGPL-3.0-or-later
"""Regression cases for layer and epoch handling in negotiation footprints."""
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from zipfile import ZipFile

import numpy as np

from seed_negotiation_snapshot import footprint


class Footprints(unittest.TestCase):
    def test_current_ripup_and_solo_commit_on_distinct_layers(self):
        before = np.array([[[0, 3]], [[0, 0]]])
        live = before.copy()
        live[1, 0, 1] = 4  # Current rip-up.
        private = before.copy()
        live[0, 0, 0] = private[0, 0, 0] = 5  # A commit before a deferred solo search.
        box = np.s_[:, :, :]
        self.assertEqual(footprint(live, private, 3, box), (2, 1))
        self.assertEqual(footprint(live, private, 2, box), (3, 2))
        self.assertEqual(footprint(live, private, 0, np.s_[:, :, :1]), (1, 1))
        self.assertEqual(footprint(live, private, None, box), ('', ''))

    def test_ripup_keeps_prior_touch_on_same_tile(self):
        self.assertEqual(footprint(np.array([9]), np.array([7]), 6, slice(None)), (1, 1))
        self.assertEqual(footprint(np.array([9]), np.array([7]), 7, slice(None)), (1, 0))


class ArchiveIntegrity(unittest.TestCase):
    def test_counts_from_direct_union_of_stamp_tile_ids(self):
        root = Path(__file__).resolve().parent
        with (root/'seed_negotiation_snapshot_windows.csv').open() as f:
            rows = list(csv.DictReader(f))
        samples = [rows[i] for i in (0, 65, 455, 1825, 5541, 12000, -1)]
        with ZipFile(root/'studypc-negotiation-snapshot.zip') as z, z.open('snapshot.tsv') as ledger:
            starts, stamps = {}, {}
            for line in ledger:
                tag = line[:1]
                if tag == b'B':
                    _, seq, _, _, epoch, *_ = line.split()
                    starts[int(seq)] = int(epoch)
                elif tag == b'G':
                    _, nx, ny, _, _ = line.split()
                    cols, rows_per_plane = (int(nx)+7)//8, (int(ny)+7)//8
                elif tag == b'S':
                    _, epoch, _, _, _, ids = line.split(maxsplit=5)
                    stamps[int(epoch)] = ids

        for row in samples:
            seq, demand, pre, post = (int(row[k]) for k in ('batch', 'epoch', 'pre', 'post_rip'))
            x0, y0, x1, y1 = (int(row[k])//8 for k in ('x0','y0','x1','y1'))
            for h in (0, 1, 2, 4, 8):
                source = starts.get(seq-h)
                if source is None:
                    self.assertEqual(row[f'H{h}_pre_epoch'], '')
                    continue
                self.assertEqual(source, int(row[f'H{h}_pre_epoch']))
                union, nonprivate = set(), set()
                for e in range(source+1, demand+1):
                    for ident in map(int, stamps[e].split()):
                        x = ident % cols
                        y = ident // cols % rows_per_plane
                        if x0 <= x <= x1 and y0 <= y <= y1:
                            union.add(ident)
                            if not pre < e <= post:
                                nonprivate.add(ident)
                self.assertEqual(len(union), int(row[f'H{h}_touched']))
                self.assertEqual(len(nonprivate), int(row[f'H{h}_nonprivate_touched']))

    def test_rejects_mutated_original_before_using_it(self):
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / 'changed.zip'
            with ZipFile(archive, 'w') as z:
                correct = hashlib.sha256(b'original raw trace').hexdigest()
                z.writestr('snapshot.tsv', b'changed raw trace')
                z.writestr('archive-sha256.json', json.dumps({'snapshot.tsv': correct}))
            checker = Path(__file__).with_name('seed_negotiation_snapshot_verify.py')
            run = subprocess.run([sys.executable, '-B', checker, archive], capture_output=True, text=True)
            self.assertNotEqual(run.returncode, 0)
            self.assertIn('ValueError: snapshot.tsv', run.stderr)


if __name__ == '__main__':
    unittest.main()
