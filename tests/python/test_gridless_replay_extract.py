"""Local copper replay extraction, with an optional real KiCad import check."""

import importlib.util
import os
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "bench" / "gridless_rt"))
import extract_replay as replay


def track(uid, ax, ay, bx, by, *, radius=10, layer=0, net=1):
    return replay.Copper(uid, net, ax, ay, bx, by, radius, layer, layer, False)


class GridlessReplayExtract(unittest.TestCase):
    def test_density_uses_segment_midpoints_not_vias(self):
        tiles = []
        for origin, count in ((-1000, 4), (0, 6), (1000, 3)):
            for i in range(count):
                tiles.append(track(str((origin, i)), origin+i, 0, origin+i+1, 1))
        for i in range(8):
            tiles.append(replay.Copper(f"via{i}", 2, -900, 0, -900, 0, 1, 0, 1, True))
        a, b = replay.choose_windows(tiles, 1000)
        self.assertEqual((a[:2], b[:2]), ((4, (-1, 0)), (6, (0, 0))))
        with self.assertRaisesRegex(ValueError, "different track densities"):
            replay.choose_windows(a[2], 1000)

    def test_pair_match_requires_layer_net_and_common_endpoint(self):
        a = track("a", 100, 0, 200, 0)
        different_net = track("c", 300, 100, 200, 0, net=2)
        other_side = track("b", 200, 0, 500, 120, layer=1)
        next_leg = track("d", 400, 100, 200, 0)
        via = replay.Copper("v", 1, 20, 0, 20, 0, 10, 0, 3, True)
        seeds, joined = replay.held_out([a, different_net, other_side, next_leg, via])
        self.assertTrue(joined)
        self.assertEqual(seeds[:3], [a, next_leg, via])
        self.assertFalse(replay.held_out([a, different_net, other_side])[1])

    def test_bounds_keep_outside_obstacle_at_max_shift_and_clearance(self):
        seed = track("a", -10, 0, 0, 0)
        touch = track("b", 120, 0, 130, 0)
        miss = track("c", 121, 0, 1000, 0)
        twin = track("d", -10, 0, 0, 0)
        self.assertEqual(replay.obstacles([seed, touch, miss, twin], [seed], 100),
                         [touch, twin])

    def test_initial_probes_use_clearance_once_and_followup_shifts_both_legs(self):
        copper = [track("0", 100, 0, 200, 0), track("1", 200, 0, 250, 50),
                  track("2", 200, 15, 200, 20), track("3", 210, 15, 210, 20)]
        via = replay.Copper("v", 1, 100, 0, 100, 0, 20, 0, 2, True)
        copper.append(via)
        opts = SimpleNamespace(queries=12, window_um=100, clearance_um=7)
        window = (4, (1, 0), copper)
        with tempfile.TemporaryDirectory() as tmp:
            files = [Path(tmp) / name for name in ("a", "b")]
            for file in files:
                replay.write_replay(file, window, copper, opts, "unit")
            self.assertEqual(files[0].read_bytes(), files[1].read_bytes())
            rows = files[0].read_text().splitlines()
        fixed = [line for line in rows if line.startswith("O ")]
        self.assertEqual(fixed, ["O 100 15 100 20 10 0 0", "O 110 15 110 20 10 0 0"])
        probes = [list(map(int, line.split()[1:])) for line in rows if line.startswith("Q ")]
        self.assertEqual(len(probes), 12)
        self.assertEqual(probes[:3], [[0, 0, 100, 0, 17, 0, 0], [100, 0, 150, 50, 17, 0, 0],
                                     [0, 0, 0, 0, 27, 0, 2]])
        self.assertNotEqual(probes[3][:2], probes[0][:2])
        self.assertEqual(probes[3][2:4], probes[4][:2])
        self.assertEqual(probes[3][:2], probes[5][:2])

    @unittest.skipUnless(os.environ.get("KR_REQUIRE_LIVE") == "1" or importlib.util.find_spec("pcbnew"),
                         "KiCad Python required")
    def test_real_four_layer_board_has_ordered_physical_spans(self):
        board = ROOT / "bench/corpus/krt/orangecrab_ext_pll.kicad_pcb"
        copper, _, stack = replay.read_board(board)
        self.assertEqual(stack[0], "F.Cu")
        self.assertEqual(stack[-1], "B.Cu")
        self.assertGreater(len(stack), 2)
        self.assertTrue(any(c.via and (c.lo, c.hi) == (0, len(stack) - 1) for c in copper))
        for c in copper:
            self.assertTrue(0 <= c.lo <= c.hi < len(stack))
            self.assertGreater(c.radius, 0)


if __name__ == "__main__":
    unittest.main()
