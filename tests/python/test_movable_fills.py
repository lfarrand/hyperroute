# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 386: a tuned pair and a matched net enter a zone fill, and KiCad fills it again with no new error."""
import collections
import json
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

try:
    import pcbnew
except ImportError:
    pcbnew = None
KICAD_CLI = shutil.which("kicad-cli")
ROUTER = os.environ.get("KR_ROUTER")


def track(net, *points, width=0.3):
    return "".join(f'(segment (start {x0} {y0}) (end {x1} {y1}) (width {width}) (layer "F.Cu") (net "{net}"))\n'
                   for (x0, y0), (x1, y1) in zip(points, points[1:]))


def pads(ref, x, rows, size=0.3):
    body = "".join(f'(pad "{i}" smd rect (at 0 {y}) (size {size} {size}) (layers "F.Cu" "F.Mask") (net "{net}"))\n'
                   for i, (y, net) in enumerate(rows, 1))
    return (f'(footprint "T:{ref}" (layer "F.Cu") (at {x} 0) (property "Reference" "{ref}" (at 0 2 0) '
            f'(layer "F.Fab")) (attr smd)\n{body})\n')


def board_text(copper, locked):
    """AUX has a zone on the full front face and a pad in each corner. GND has the back face."""
    corners = "".join(pads(ref, x, ((3, "AUX"), (27, "AUX")), 1) for ref, x in (("J1", 3), ("J2", 41)))
    zones = "".join(f'(zone {lock} (net "{net}") (layer "{layer}") (hatch edge 0.5) (connect_pads (clearance 0.15)) '
                    '(min_thickness 0.2) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))\n'
                    ' (polygon (pts (xy 1 1) (xy 43 1) (xy 43 29) (xy 1 29))))\n'
                    for net, layer, lock in (("AUX", "F.Cu", "(locked yes)" if locked else ""), ("GND", "B.Cu", "")))
    return ('(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0") (general (thickness 1.6))\n'
            '(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user) '
            '(35 "F.Fab" user))\n(setup (pad_to_mask_clearance 0))\n' + corners + copper + zones +
            '(gr_rect (start 0 0) (end 44 30) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")))\n')


# USB_P has a bump at U1, so USB_N is 0.65 mm too short.
PAIR = (pads("U1", 8, ((14, "USB_P"), (14.5, "USB_N"))) + pads("U2", 28, ((14, "USB_P"), (14.5, "USB_N"))) +
        track("USB_P", (8, 14), (8.5, 14), (8.8, 13.7), (8.8, 13.323), (9.1, 13.023), (9.9, 13.023), (10.2, 13.323),
              (10.2, 13.7), (10.5, 14), (28, 14)) + track("USB_N", (8, 14.5), (28, 14.5)))
# WUSB_N is 0.25 mm too short. The gap is 0.7 mm, and the class of the pair has more clearance than the zone.
WIDE_PAIR = (pads("U1", 8, ((14, "WUSB_P"), (15, "WUSB_N"))) + pads("U2", 28, ((14, "WUSB_P"), (15, "WUSB_N"))) +
             track("WUSB_P", (8, 14), (8.8, 14), (9.1, 13.7), (9.9, 13.7), (10.2, 14), (28, 14)) +
             track("WUSB_N", (8, 15), (28, 15)))
WIDE_CLASS = {"clearance": 0.5, "diff_pair_gap": 0.7}
# D1 is 6 mm shorter than D0.
BUS = (pads("U1", 6, ((8, "D0"),)) + pads("U2", 36, ((8, "D0"),)) + pads("U3", 9, ((20, "D1"),)) +
       pads("U4", 33, ((20, "D1"),)) + track("D0", (6, 8), (36, 8)) + track("D1", (9, 20), (33, 20)))
JOBS = {"tuner": (PAIR, ["--tune-diff-pair", "USB", "--report", "REPORT", "--input"], [[]], "USB_N"),
        "tuner, wide class": (WIDE_PAIR, ["--tune-diff-pair", "WUSB", "--report", "REPORT", "--input"], [[]], "WUSB_N"),
        "matcher": (BUS, ["--length-group", "bus:D*;tol=0.2mm", "--length-report", "REPORT", "--match-lengths"],
                    [["--threads", n] for n in ("1", "4", "16")], "D1")}


@unittest.skipUnless((pcbnew and KICAD_CLI and ROUTER) or os.environ.get("KR_REQUIRE_LIVE") == "1",
                     "needs KiCad 10 and KR_ROUTER")
class MovableFills(unittest.TestCase):
    def fill(self, path):
        board = pcbnew.LoadBoard(str(path))
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
        board.Save(str(path))
        return board

    def drc(self, path):
        report = path.with_suffix(".drc.json")
        subprocess.run([KICAD_CLI, "pcb", "drc", "--format", "json", "--severity-error", "-o", str(report), str(path)],
                       check=True, capture_output=True)
        data = json.loads(report.read_text(encoding="utf-8"))
        return collections.Counter(v["type"] for v in data["violations"]), len(data["unconnected_items"])

    def run_job(self, folder, name, locked):
        """The report and the board of the router. The tuner uses one thread and has no option for it."""
        copper, args, runs, _ = JOBS[name]
        source = folder / "in.kicad_pcb"
        source.write_text(board_text(copper, locked), encoding="utf-8")
        rules = {"min_clearance": 0.15, "min_copper_edge_clearance": 0.5, "min_track_width": 0.15}
        net_class = {"name": "Default", "clearance": 0.15, "track_width": 0.3, "diff_pair_width": 0.3, "diff_pair_gap": 0.2,
                     **(WIDE_CLASS if copper is WIDE_PAIR else {})}
        source.with_suffix(".kicad_pro").write_text(json.dumps(
            {"board": {"design_settings": {"rules": rules}}, "net_settings": {"classes": [net_class]}}), encoding="utf-8")
        shutil.copy(source.with_suffix(".kicad_pro"), folder / "out.kicad_pro")
        self.fill(source)
        self.assertEqual(self.drc(source), (collections.Counter(), 0))
        out, report = folder / "out.kicad_pcb", folder / "report.json"
        results = set()
        for more in runs:
            out.unlink(missing_ok=True)
            done = subprocess.run([ROUTER, *(str(report) if a == "REPORT" else a for a in args), str(source),
                                   "--output", str(out), *more], capture_output=True, text=True)
            self.assertIn(done.returncode, (0, 2), done.stdout + done.stderr)
            results.add((done.returncode, report.read_text(encoding="utf-8"),
                         out.read_text(encoding="utf-8") if out.exists() else ""))
        self.assertEqual(len(results), 1)
        return results.pop()[1], out

    def test_new_copper_in_a_fill_is_clean_after_a_refill(self):
        for name in JOBS:
            with self.subTest(job=name), tempfile.TemporaryDirectory() as tmp:
                report, out = self.run_job(Path(tmp), name, locked=False)
                self.assertIn("enters the zone fill of net 'AUX'", report)
                self.assertGreater(self.drc(out)[0]["clearance"], 0)  # the old fill
                board = self.fill(out)
                self.assertGreater(sum(t.GetNetname() == JOBS[name][3] for t in board.GetTracks()), 4)
                self.assertEqual(self.drc(out), (collections.Counter(), 0))

    def test_a_locked_fill_stays_an_obstacle(self):
        for name in JOBS:
            with self.subTest(job=name), tempfile.TemporaryDirectory() as tmp:
                report, out = self.run_job(Path(tmp), name, locked=True)
                self.assertNotIn("enters the zone fill", report)
                if out.exists():
                    self.assertEqual(sum(t.GetNetname() == JOBS[name][3] for t in pcbnew.LoadBoard(str(out)).GetTracks()), 1)


if __name__ == "__main__":
    unittest.main()
