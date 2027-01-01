# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 384. Compare the two DSN exports and check each route with KiCad."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1] / "tools"))

import dsn_compare  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import test_no_swig_harness as harness  # noqa: E402
import test_permitted_keepouts as gaps  # noqa: E402
import test_track_arcs as arcs  # noqa: E402


def examples():
    make = harness.ReaderFaults
    parts = make.part("A", 5) + make.part("B", 25)
    edges = "".join(f'(gr_line (start {a}) (end {b}) (stroke (width 0.05) (type default)) (layer "Edge.Cuts"))'
                    for a, b in [("0 0", "40 0"), ("40 0", "40 30"), ("40 30", "0 30"), ("0 30", "0 0.01")])
    yield "outline", make.board(parts, edges), gaps.project()

    def board(pads):
        return make.board(pads, '(gr_rect (start 0 0) (end 40 30) (stroke (width 0.05) (type default)) '
                                '(fill no) (layer "Edge.Cuts"))')

    pro = gaps.project()
    settings = pro["net_settings"]
    settings["meta"] = {"version": 2}
    settings["netclass_patterns"] = [{"pattern": "SIG", "netclass": "Default"}]
    settings["classes"].append(dict(settings["classes"][0], name="Wide", nets=["SIG"],
                                    track_width=0.4, clearance=0.35))
    yield "members", board(parts), pro
    for side in "FB":
        for angle in range(0, 360, 90):
            trap = make.part("A", 5, "trapezoid", "(rect_delta 0 0.8)", side, angle)
            yield f"trap{side}{angle}", board(trap + make.part("B", 25, side=side)), gaps.project()
    for width in (0, 0.3):
        extra = ("(options (anchor rect)) (primitives (gr_poly "
                 f"(pts (xy -1.5 -1) (xy 1.5 -1) (xy 1.5 1) (xy -1.5 1)) (width {width}) (fill yes)))")
        yield f"custom{width}", board(make.part("A", 5, "custom", extra) + make.part("B", 25)), gaps.project()
    yield "refs", board(make.part("", 5) + make.part("", 10) + make.part("X", 15) + make.part("X", 20)), gaps.project()
    yield "holes", gaps.board_text(gaps.holes(0.8)), gaps.project(0.15)
    mask = gaps.board_text(gaps.lands(0.55), mask=0.2)
    yield "mask", mask, gaps.project(0.15, severity="ignore")
    yield "mask_error", mask, gaps.project(0.15, severity="error")
    yield "arc", None, None


@unittest.skipUnless(arcs.LIVE or os.environ.get("KR_REQUIRE_LIVE") == "1", "needs KiCad, pcbnew and KR_ROUTER")
class BoardReaderClosure(unittest.TestCase):
    def test_routes(self):
        for name, text, project in examples():
            with self.subTest(board=name), tempfile.TemporaryDirectory() as folder:
                if name == "arc":
                    src = arcs.write_board(folder, locked=True)
                else:
                    src = os.path.join(folder, "board.kicad_pcb")
                    Path(src).write_text(text, encoding="utf-8")
                    Path(src).with_suffix(".kicad_pro").write_text(json.dumps(project), encoding="utf-8")
                exports = []
                for mode in ("native", "free", "swig"):
                    with self.subTest(reader=mode):
                        out = Path(folder, mode)
                        out.mkdir()
                        routed = str(out / "board.routed.kicad_pcb")
                        kr.copy_project_rules(src, routed)
                        if mode == "native":
                            args = ["--pcb-in", src, "--pcb-out", routed]
                        else:
                            reader = kr.BoardReader(no_swig=mode == "free")
                            dsn, ses = out / "board.dsn", out / "board.ses"
                            kr.export_for_routing(src, str(dsn), reader=reader)
                            exports.append(dsn.read_text(encoding="utf-8"))
                            args = ["--input", str(dsn), "--output", str(ses), *kr.project_rules(src)]
                        if name == "arc":
                            args += ["--net-layers", "S:F.Cu"]
                        done = subprocess.run([arcs.ROUTER, *args], capture_output=True, text=True, timeout=120)
                        blocked = name == "mask_error"
                        self.assertEqual(done.returncode, 2 if blocked else 0, done.stdout + done.stderr)
                        if mode != "native":
                            kr.import_ses(src, str(ses), routed, reader=reader)
                        report = kr.drc(routed)
                        self.assertEqual(report["violation_types"], {})
                        self.assertEqual(report["unconnected"], int(blocked))
                self.assertEqual(len(exports), 2)
                comparison = dsn_compare.compare_dsn_texts(*exports)
                self.assertTrue(comparison["equal"], comparison["diffs"])


if __name__ == "__main__":
    unittest.main()
