# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, ledger, words
from layer_bound_evidence import binary
from seed_coupled_policy import study
from seed_coupled_policy_replay import clip, prepare, run_kernel, study as replay
from seed_queue_codec import original_section, U32
from write_journal_evidence import directories

# A 17x16x4 board with one 8x8 core tile. All tracks are disabled by default.
# Two seeds can have the same f. A missing neighbor can interrupt a partial row.
ONE = 0x3f800000
PRIORITY = 0x80000000 << 32


def fixture(nodes, floor=None, tracks=False, via=False, stale=False):
    p = [3, 1, 0, 17, 16, 4, 1, 1, 0, 0, 16, 15, 0, 0, 8, 8, 0, 0,
         ONE, ONE, 2, 0, 0, 0 if tracks else 15, 1, 0]
    keys = tuple(PRIORITY+n for n in nodes)
    head = p + list(words(original_section(keys, floor))) + [0]*72 + [ONE]*32 + [0]*25 + [0]
    sites, labels = [0]*(64*6), [0]*(4*64*9)
    for i in range(64):
        sites[6*i:6*i+6] = [U32, int(via!='halo'), 0, 0, 0, 1]
    for i in range(4*64):
        labels[9*i+1:9*i+5] = [U32, 1, 8, 0x0fffffff]
    if nodes and via:
        n = nodes[-1]
        slot = n//17*8+n%17
        labels[slot*9+3] = 0
        # 8 names the next tile, 0 names a visible node with an unavailable generation.
        labels[slot*9+1] = 0 if via=='stamp' else 8
        if via=='stamp':
            labels[2] = 0
        for l in (1, 2, 3):
            labels[(l*64+slot)*9+2] = 0
    if stale:
        labels[9*(nodes[-1]//17*8+nodes[-1]%17)+2] = 0
    if tracks:
        # Only this destination admits an offer. It is visited before the missing
        # diagonal read on the next instruction of the interrupted row.
        labels[9*(7*8+1)+2] = 0
    bound = [17, 16, 0, 0, 0, 0, 0, 0x3ff00000, 1, 4, 0, 0, 0, 16, 15, 0]
    return binary(head+sites+labels), bound


class CoupledPolicyTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.folder = Path(cls.tmp.name)
        cls.exe = prepare(cls.folder)

    def run_fixture(self, *args, **kwargs):
        raw, bound = fixture(*args, **kwargs)
        return run_kernel(self.exe, self.folder, raw, bound)

    def test_all_training_and_held_windows(self):
        training, rows = study()
        for name, data in [('training', training), ('windows', rows),
                           ('replay', replay(self.exe, self.folder))]:
            self.assertEqual((ROOT/f'seed_coupled_policy_{name}.csv').read_bytes(), as_csv(data).encode())

    def test_equal_priority_and_equal_combined_key(self):
        stop, rows, _, _ = self.run_fixture([1, 2], floor=PRIORITY+2)
        self.assertEqual((stop, [r[0] for r in rows]), (2, [1]))
        self.assertEqual(self.run_fixture([1, 1], floor=PRIORITY+1)[:2], (2, []))
        self.assertEqual(self.run_fixture([], floor=0)[:2], (2, []))
        self.assertEqual(self.run_fixture([])[:2], (6, []))
        # A local heap draining after a valid pop also requires scalar handback.
        stop, rows, _, _ = self.run_fixture([1], floor=PRIORITY+2)
        self.assertEqual((stop, [r[0] for r in rows]), (2, [1]))

    def test_clipped_partial_row_discards_all_its_writes(self):
        stop, rows, _, _ = self.run_fixture([18, 119], tracks=True)
        self.assertEqual((stop, [r[0] for r in rows]), (1, [18]))
        # Widen the board directory coverage by limiting the scalar rectangle to
        # row 7. The previously interrupted row now returns its pending offer.
        raw, bound = fixture([18, 119], tracks=True)
        p = list(words(raw))
        p[11] = bound[14] = 7
        _, completed, _, _ = run_kernel(self.exe, self.folder, binary(p), bound)
        self.assertEqual((completed[1][0], completed[1][2], completed[1][7]), (119, 1, 120))

    def test_missing_occupancy_parent_and_generation_after_valid_prefix(self):
        for mode, stop in [('halo', 1), ('parent', 4), ('stamp', 4)]:
            code, rows, _, _ = self.run_fixture([1, 24], via=mode)
            self.assertEqual((code, [r[0] for r in rows]), (stop, [1]), mode)
        code, rows, _, _ = self.run_fixture([1, 2], stale=True)
        self.assertEqual((code, [r[0] for r in rows]), (1, [1]))

    def test_archived_tie_crosses_capacity_at_pop_82(self):
        with ZipFile(ROOT/'m5-seed-edge-demand.zip') as z:
            w = 13982
            raw = z.read(f'full/tiles-{w}-0.bin')
            tiles, _ = directories(words(raw))
            offset = next(r[2] for r in ledger(z.read('full/checks/video.log').decode(), 'hr_fused_bounds')
                          if r[0] == w)
            bound = words(z.read(f'full/wire-{w}-0.bin'))[offset:]
            for cap, expected in [(75, (2, 81)), (76, (1, 156))]:
                packet, _ = clip(raw, tiles, cap)
                stop, rows, _, _ = run_kernel(self.exe, self.folder, packet, bound)
                self.assertEqual((stop, len(rows)), expected)
