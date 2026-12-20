# SPDX-License-Identifier: AGPL-3.0-or-later
from dataclasses import replace
import gzip
import io
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from seed_union_tiles import Image, ROOT, as_csv, combine, study


class UnionTiles(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with ZipFile(ROOT/'m5-seed-edge-demand.zip') as full, ZipFile(ROOT/'seed_coupled_route.zip') as coupled:
            cls.full = Image.parse(full.read('full/tiles-1811-0.bin'))
            cls.coupled = Image.parse(coupled.read('tiles-1811-0.bin'))

    def test_full_native_replay(self):
        journal = io.StringIO()
        with TemporaryDirectory() as tmp:
            rows = study(Path(tmp), journal)
        self.assertEqual(as_csv(rows), (ROOT/'seed_union_tiles.csv').read_text())
        with gzip.open(ROOT/'seed_union_tiles_rows.jsonl.gz','rt') as saved:
            self.assertEqual(saved.read(), journal.getvalue())
        extras = list(map(json.loads, journal.getvalue().splitlines()))
        self.assertEqual(len(extras), 868)
        self.assertEqual(sum(len(r['probes']) for r in extras), 2923)

    def test_generation_mismatch(self):
        head = list(self.full.head)
        head[7] ^= 1
        with self.assertRaisesRegex(ValueError, 'generation'):
            combine(replace(self.full, head=tuple(head)), self.coupled)

    def test_shared_parent_cannot_change(self):
        tile = min(self.full.core.keys() & self.coupled.core.keys())
        site, layers = self.full.core[tile]
        first = list(layers[0])
        first[1] ^= 1
        core = self.full.core | {tile:(site, (tuple(first), *layers[1:]))}
        with self.assertRaisesRegex(ValueError, 'overlap core'):
            combine(replace(self.full, core=core), self.coupled)

    def test_core_promotion_requires_occupancy_agreement(self):
        tile = min(self.full.halo.keys() & self.coupled.core.keys())
        block, *counts = self.full.halo[tile]
        halo = self.full.halo | {tile:(block^1, *counts)}
        with self.assertRaisesRegex(ValueError, 'halo and core'):
            combine(replace(self.full, halo=halo), self.coupled)

    def test_halo_cannot_be_promoted_without_a_core(self):
        union = combine(self.full,self.coupled)
        self.assertEqual(union.core.keys(), self.full.core.keys() | self.coupled.core.keys())
        self.assertTrue(union.halo.keys().isdisjoint(union.core))
        self.assertEqual(Image.parse(union.emit()).halo, union.halo)
