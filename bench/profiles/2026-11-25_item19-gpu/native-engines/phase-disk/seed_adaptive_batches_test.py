# SPDX-License-Identifier: AGPL-3.0-or-later
"""Regression checks for key lifetimes, stale entries and batch retirement."""
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from seed_adaptive_batches import ARCHIVE, RESULT, online, prepare, stage_bounds


class Bounds(unittest.TestCase):
    def test_expired_key_does_not_seed_its_replacement(self):
        # 3 is produced by 1, consumed as stale, then rebuilt by 5.
        b = stage_bounds([1], [1,4,5,3], [[1],[3,4],[5],[3]], [[3,4],[5],[3],[]], [], (4,))
        self.assertEqual((b['min_key_depth'], b['live_depth_lower'], b['fifo_depth']), (3,4,4))
        self.assertEqual(b['ordered'][0]['min_batches'], 4)

    def test_duplicate_keys_need_separate_copies(self):
        b = stage_bounds([2,2], [2,2,2], [[2],[2],[2]], [[2],[],[]], [], (4,))
        self.assertEqual(b['ordered'][0]['min_batches'], 2)
        self.assertEqual(b['accepted_with_multiple_copies'], 2)
        self.assertEqual(b['fifo_depth'], 2)

    def test_reject_wrong_scalar_order(self):
        with self.assertRaisesRegex(ValueError, 'raw minimum'):
            stage_bounds([1,2], [2], [[2]], [[]], [1], (4,))


class Transactions(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.path = Path(cls.tmp.name)
        with ZipFile(ARCHIVE) as z:
            prepare(z.read, cls.path)

    def test_rollback_and_barrier_at_width_64(self):
        stages = online(self.path, 64)
        expected = json.loads(RESULT.read_bytes())
        self.assertEqual(stages, [r for r in expected['online'] if r['lanes'] == 64])
        coarse, fine = stages
        self.assertEqual((coarse['barrier'],fine['goal']), (1,1))
        for r in stages:
            self.assertGreater(r['preempted'], 0)
            self.assertGreater(r['label_conflict'], 0)
            self.assertGreater(r['stale_only_batches'], 0)
            self.assertGreater(r['proposals'], r['raw'])

    def test_scalar_control(self):
        for r in online(self.path, 1):
            self.assertEqual(r['batches'], r['raw'])
            self.assertEqual(r['proposals'], r['raw'])
            self.assertEqual(r['preempted'] + r['label_conflict'] + r['failed_proposals'], 0)

    def reject_mutation(self, name, offset, message):
        with (self.path/name).open('r+b') as f:
            f.seek(offset)
            original = f.read(1)
            f.seek(offset)
            f.write(bytes([original[0] ^ 1]))
            f.flush()
            try:
                proc = subprocess.run([self.path/'check',self.path,'4'], capture_output=True,text=True)
                self.assertNotEqual(proc.returncode, 0)
                self.assertIn(message, proc.stderr)
            finally:
                f.seek(offset)
                f.write(original)

    def test_directed_offer_label_control(self):
        self.reject_mutation('offers', 16, 'directed offer or label mismatch')

    def test_second_stage_queue_control(self):
        self.reject_mutation('post2', 0, 'post2')


if __name__ == '__main__':
    unittest.main()
