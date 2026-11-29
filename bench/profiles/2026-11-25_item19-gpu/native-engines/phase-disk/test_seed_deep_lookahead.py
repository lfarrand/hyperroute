# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check shared residual work and the six archived deadline comparisons."""
import subprocess
import sys
import unittest

from seed_deep_lookahead import HERE, possible_passes


class Lookahead(unittest.TestCase):
    def test_residual_is_shared_across_nets(self):
        windows = [dict(phase='second chance', net=net, penalised=False, ordinal=i, count=count)
                   for i, (net, count) in enumerate([(1, 4), (1, 3), (2, 4), (2, 3)])]
        accepted = {(1, 0): 5, (2, 0): 6, (2, 1): 4}
        # Net 2 needs three units of unobserved work. Net 1 cannot spend those units as well.
        tight = possible_passes(windows, [()] * 4, accepted, 19)
        self.assertEqual(tight, {0: {(1, 0)}, 1: {(1, 1)}, 2: {(2, 0)}, 3: {(2, 1)}})
        loose = possible_passes(windows, [()] * 4, accepted, 22)
        self.assertEqual(loose[0], {(1, 0), (1, 1)})

    def test_archived_model(self):
        output = subprocess.check_output([sys.executable, '-B', str(HERE / 'seed_deep_lookahead.py')], text=True)
        rows = [line.split() for line in output.splitlines() if line.startswith(('hip ', 'cpu '))]
        self.assertEqual(len(rows), 6)
        for engine, trial, neg_target, neg_miss, needed, ready, demanded, target, floor, speed in rows:
            with self.subTest(engine=engine, trial=trial):
                self.assertGreater(float(neg_miss), 0)
                self.assertLess(float(ready), float(needed))
                self.assertGreater(float(demanded), float(needed))
                self.assertGreater(float(floor), float(target))
                self.assertGreater(float(speed), 8.65)
