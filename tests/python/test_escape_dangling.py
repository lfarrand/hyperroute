# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 361: escape lanes leave no dangling track in KiCad, and no connection is lost."""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import kicad_roundtrip as kr  # noqa: E402

ROUTER = os.environ.get("KR_ROUTER")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"
LIVE = unittest.skipUnless(REQUIRE_LIVE or (ROUTER and shutil.which("kicad-cli")), "needs kicad-cli and KR_ROUTER")
DEMO = "/usr/share/kicad/demos/pic_programmer/pic_programmer.kicad_pcb"


def dangling(board):
    """KiCad's dangling tracks and vias. They are warnings, so drc() does not list them."""
    report = os.path.splitext(board)[0] + ".all.json"
    subprocess.run(["kicad-cli", "pcb", "drc", "--severity-all", "--format", "json", "-o", report, board],
                   check=True, capture_output=True)
    with open(report, encoding="utf-8") as f:
        return [v for v in json.load(f)["violations"] if v["type"] in ("track_dangling", "via_dangling")]


@LIVE
class EscapeLanesInKiCad(unittest.TestCase):
    def check(self, source, flags=("--escape-lanes",)):
        with tempfile.TemporaryDirectory() as tmp:
            name = os.path.splitext(os.path.basename(source))[0]
            row = kr.run(source, tmp, ROUTER, [*flags, "--threads", "4"])
            routed = os.path.join(tmp, name + ".routed.kicad_pcb")
            with open(os.path.join(tmp, name + ".route.json"), encoding="utf-8") as f:
                report = json.load(f)
            if "--route-tidy" in flags:
                self.assertGreater(report["route_tidy"]["edits_committed"], 0)
            else:
                self.assertGreater(report["escape_lanes"]["pads_used"], 0)
            self.assertEqual(dangling(routed), [])
            self.assertEqual(row["new_violations"], [])
            # KiCad finds each connection that the router reports.
            self.assertEqual(report["connections_routed"], report["connections"])
            self.assertEqual(row["drc"]["unconnected"], 0)

    @unittest.skipUnless(REQUIRE_LIVE or os.environ.get("KR_TESTS"), "needs KR_TESTS")
    def test_edge_contacts(self):
        # Import the two trimmed sessions from the C++ test. The companion board without
        # the bridge must have one open connection, even though the copper edges touch.
        cases = {
            "via": (("rect", 3.9, 2.15, 0.4, 0.25), ("rect", 3.375, 2.45, 0.4, 0.25),
                    "3.9 2.15", "3.65 2.4"),
            "stub": (("circle", 2, 2, 0.1, 0.1), ("circle", 2, 4, 0.4, 0.4),
                     "2 2.125", "2 4"),
        }
        with tempfile.TemporaryDirectory() as tmp:
            result = subprocess.run([os.environ["KR_TESTS"], "[lane_overlap]"],
                                    env=dict(os.environ, KR_LANE_SESSIONS=tmp), capture_output=True, text=True)
            for name, (first, second, start, end) in cases.items():
                with self.subTest(bridge=name):
                    base = os.path.join(tmp, name)
                    pads = "".join(
                        f'(pad "{i}" smd {shape} (at {x} {y}) (size {w} {h}) (layers "F.Cu") (net 1 "N"))'
                        for i, (shape, x, y, w, h) in enumerate((first, second), 1))
                    with open(base + ".kicad_pcb", "w", encoding="utf-8") as f:
                        f.write(f'''(kicad_pcb (version 20240108) (generator "test")
                          (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
                          (net 1 "N")
                          (footprint "Test" (layer "F.Cu") (at 0 0) {pads})
                          (segment (start {start}) (end {end}) (width 0.15) (layer "F.Cu") (net 1)))''')
                    self.assertEqual(kr.drc(base + ".kicad_pcb")["unconnected"], 1)
                    routed = base + ".routed.kicad_pcb"
                    kr.import_ses(base + ".kicad_pcb", base + ".ses", routed)
                    self.assertEqual(kr.drc(routed)["unconnected"], 0)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    # Before item 361, the lanes left 6 dangling tracks on the first board and 3 on the second.
    def test_krt_board(self):
        self.check(os.path.join(ROOT, "bench", "corpus", "krt", "lvds_converter_dualclk.kicad_pcb"))

    def test_route_tidy_dangling(self):
        # On this board, the old pad entry pass left an open track end in both modes.
        source = os.path.join(ROOT, "bench", "corpus", "krt", "flat_hierarchy.kicad_pcb")
        for flags in (("--route-tidy",), ("--escape-lanes", "--route-tidy")):
            with self.subTest(flags=flags):
                self.check(source, flags)

    @unittest.skipUnless(REQUIRE_LIVE or os.path.exists(DEMO), "needs the KiCad demos")
    def test_demo_board(self):
        self.check(DEMO)


if __name__ == "__main__":
    unittest.main()
