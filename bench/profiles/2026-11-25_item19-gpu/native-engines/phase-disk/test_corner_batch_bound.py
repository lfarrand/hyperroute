# SPDX-License-Identifier: AGPL-3.0-or-later
import shutil
import struct
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from corner_batch_bound import ROOT, as_csv, clock_budgets, study


@unittest.skipUnless(shutil.which("c++"), "requires C++20")
class CornerBatchBound(unittest.TestCase):
    def test_all_settlements_and_clock_joins(self):
        rows = study()
        self.assertEqual(as_csv(rows), (ROOT / "corner-batch-bound.csv").read_text())
        self.assertEqual(as_csv(clock_budgets(rows)), (ROOT / "corner-batch-clocks.csv").read_text())

    def test_published_offers_seeds_distances_and_build_boundaries(self):
        def trace(pops, mask=0):
            header = struct.pack("<10I4Q", 0, 0, 0, 3444, 1180, mask, 0, 0, 1, 1, 0, 0, 0, 0)
            return (b"HRD1" + header + struct.pack("<5I", 0, 0, len(pops), 1, 0)
                    + b"".join(struct.pack("<If", vertex, cost) for vertex, cost in pops))

        plane = 863*297
        chain = trace([(0, 0), (1, 0), (2, 4), (3, 8), (plane+2, 5)])
        with TemporaryDirectory() as tmp:
            binary = Path(tmp) / "bound"
            subprocess.run(["c++", "-std=c++20", str(ROOT / "corner_batch_bound.cpp"), "-o", str(binary)], check=True)
            command = [binary, "3445", "1181", "4"]
            result = subprocess.check_output(command, input=chain+chain)
            self.assertEqual(result.splitlines(), [b"5,3,2,1,0,3,2,1,0"]*2)
            for invalid in (trace([(2, 0)]), trace([(1, 0), (2, 4), (3, 3)]),
                            trace([(1, 0), (2, 1)], mask=1)):
                run = subprocess.run(command, input=chain+invalid, capture_output=True)
                self.assertNotEqual(run.returncode, 0)
                self.assertIn(b"no seed or earlier admissible producer", run.stderr)
