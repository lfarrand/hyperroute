# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 385: live KiCad 10.0.9 verification for the four router-vs-KiCad faults."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import kicad_roundtrip as rt  # noqa: E402

REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def _find_router():
    env = os.environ.get("KR_ROUTER") or os.environ.get("HYPERROUTE")
    if env and os.path.isfile(env):
        return env
    exe = "hyperroute.exe" if os.name == "nt" else "hyperroute"
    for cand in (
        ROOT / "build" / exe,
        ROOT / "build" / "Release" / exe,
        ROOT / "build-gcc13" / exe,
    ):
        if cand.is_file():
            return str(cand)
    return shutil.which("hyperroute")


def _kicad_cli():
    return shutil.which("kicad-cli")


def _pcb_with_tracks(tracks, *, zones="", second_layer="F.Cu"):
    seg_lines = [
        f'  (segment (start {x0:.6f} {y0:.6f}) (end {x1:.6f} {y1:.6f}) (width {w:.6f}) (layer "{layer}") (net 1))'
        for x0, y0, x1, y1, w, layer in tracks
    ]
    return f"""(kicad_pcb
  (version 20241229)
  (generator "pcbnew")
  (generator_version "10.0")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (net 1 "SIG")
  (gr_rect (start 0 0) (end 40 20) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))
  (footprint "Test:P" (layer "F.Cu") (at 10 10)
    (property "Reference" "U1" (at 0 -2 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (property "Value" "V" (at 0 2 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 1 "SIG"))
  )
  (footprint "Test:P" (layer "{second_layer}") (at 30 10)
    (property "Reference" "U2" (at 0 -2 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (property "Value" "V" (at 0 2 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "{second_layer}") (net 1 "SIG"))
  )
{chr(10).join(seg_lines)}
{zones}
)
"""


def _four_layer_plane_window_pcb():
    """Reduced i2c-moist-sensor board: 4-layer board with a 2-vertex degenerate zone cutout on In2.Cu."""
    return """(kicad_pcb
  (version 20241229)
  (generator "pcbnew")
  (generator_version "10.0")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (4 "In1.Cu" signal)
    (6 "In2.Cu" signal)
    (2 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (net 1 "GND")
  (net 2 "SIG")
  (gr_rect (start 0 0) (end 30 30) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))
  (footprint "Test:P" (layer "F.Cu") (at 6 15)
    (property "Reference" "U1" (at 0 -2 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (property "Value" "V" (at 0 2 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 2 "SIG"))
  )
  (footprint "Test:P" (layer "F.Cu") (at 24 15)
    (property "Reference" "U2" (at 0 -2 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (property "Value" "V" (at 0 2 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 2 "SIG"))
  )
  (footprint "Test:P" (layer "F.Cu") (at 15 6)
    (property "Reference" "G1" (at 0 -2 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (property "Value" "V" (at 0 2 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu") (net 1 "GND"))
  )
  (zone (net 1) (net_name "GND") (layer "In2.Cu") (hatch edge 0.5)
    (connect_pads (clearance 0.2)) (min_thickness 0.2)
    (polygon (pts (xy 2 2) (xy 28 2) (xy 28 28) (xy 2 28)))
  )
)
"""


def _drc_unconnected(kicad_cli, pcb_path, out_json):
    subprocess.run(
        [kicad_cli, "pcb", "drc", "--format", "json", "--output", str(out_json), str(pcb_path)],
        check=True,
        capture_output=True,
    )
    data = json.loads(Path(out_json).read_text(encoding="utf-8"))
    return len(data.get("unconnected_items", [])), data


class Item385KiCadTests(unittest.TestCase):
    def setUp(self):
        self.router = _find_router()
        self.kicad = _kicad_cli()

    def _require_router(self):
        if not self.router:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but hyperroute binary was not found")
            self.skipTest("hyperroute binary not found")

    def _require_kicad(self):
        if not self.kicad:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but kicad-cli was not found")
            self.skipTest("kicad-cli not found")

    def test_connection_cases_match_kicad(self):
        self._require_router()
        self._require_kicad()
        # Three cases required by Item 385:
        # 1. Endpoint inside the copper of the other track -> connected (0 open).
        # 2. Overlap without an endpoint (X crossing) -> connected (0 open).
        # 3. Edges that only touch (collinear and parallel) -> open (1 open).
        cases = [
            ("end_inside", [(10, 10, 20, 10, 0.4, "F.Cu"), (20.15, 10, 30, 10, 0.4, "F.Cu")], 0),
            ("cross_overlap", [(10, 10, 25, 10, 0.4, "F.Cu"), (18, 5, 18, 15, 0.4, "F.Cu"),
                               (18, 15, 30, 15, 0.4, "F.Cu"), (30, 15, 30, 10, 0.4, "F.Cu")], 0),
            ("edges_touch_collinear", [(10, 10, 20, 10, 0.4, "F.Cu"), (20.4, 10, 30, 10, 0.4, "F.Cu")], 1),
            ("edges_touch_parallel", [(10, 10, 25, 10, 0.4, "F.Cu"), (15, 10.4, 30, 10.4, 0.4, "F.Cu"),
                                      (30, 10.4, 30, 10, 0.4, "F.Cu")], 1),
        ]
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            for name, tracks, expected_open in cases:
                pcb = root / f"{name}.kicad_pcb"
                pcb.write_text(_pcb_with_tracks(tracks), encoding="utf-8")
                kicad_open, _ = _drc_unconnected(self.kicad, pcb, root / f"{name}.drc.json")
                self.assertEqual(kicad_open, expected_open, f"KiCad mismatch on {name}")

                dsn = root / f"{name}.dsn"
                rt.export_for_routing(str(pcb), str(dsn), keep_pours=False, reader=rt.BoardReader(True))
                ses = root / f"{name}.ses"
                rep = root / f"{name}.route.json"
                proc = subprocess.run(
                    [self.router, "--input", str(dsn), "--output", str(ses), "--report", str(rep), "--threads", "1"],
                    capture_output=True,
                    text=True,
                )
                self.assertEqual(proc.returncode, 0, proc.stderr)
                report = json.loads(rep.read_text(encoding="utf-8"))
                expected_existing = 1 - expected_open
                self.assertEqual(
                    report["connections_existing"],
                    expected_existing,
                    f"HyperRoute connections_existing disagreed with KiCad on {name}: {report}",
                )
                self.assertEqual(report["connections_routed"], 1)

    def test_clamp_net_class_min(self):
        self._require_router()
        self._require_kicad()
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            pcb = root / "small.kicad_pcb"
            pcb.write_text(_pcb_with_tracks([], second_layer="B.Cu"), encoding="utf-8")
            project = {
                "board": {"design_settings": {"rules": {
                    "min_track_width": 0.25, "min_clearance": 0.2,
                    "min_via_diameter": 0.7, "min_through_hole_diameter": 0.35,
                }}},
                "net_settings": {"classes": [{
                    "name": "Default", "track_width": 0.15, "clearance": 0.12,
                    "via_diameter": 0.5, "via_drill": 0.25,
                }]},
            }
            pcb.with_suffix(".kicad_pro").write_text(json.dumps(project), encoding="utf-8")
            reader = rt.BoardReader(True)
            dsn = pcb.with_suffix(".dsn")
            rt.export_for_routing(str(pcb), str(dsn), keep_pours=False, reader=reader)
            for mode, flags in (("default", []), ("clamp", ["--clamp-net-class-min"]),
                                ("native", ["--clamp-net-class-min", "--pcb-in", str(pcb)])):
                if mode == "native":
                    # Only the board has a project file at this point.
                    dsn = dsn.rename(root / "export.dsn")
                ses = root / f"{mode}.ses"
                routed = root / f"{mode}.kicad_pcb"
                proc = subprocess.run(
                    [self.router, "--input", str(dsn), "--output", str(ses), "--threads", "1", *flags],
                    capture_output=True, text=True,
                )
                self.assertEqual(proc.returncode, 0, proc.stderr)
                rt.import_ses(str(pcb), str(ses), str(routed), reader=reader)
                unconnected, drc = _drc_unconnected(self.kicad, routed, root / f"{mode}.drc.json")
                self.assertEqual(unconnected, 0, drc)
                errors = [v["type"] for v in drc["violations"] if v["severity"] == "error"]
                if mode == "default":
                    self.assertIn("track_width", errors, drc)
                    self.assertIn("via_diameter", errors, drc)
                    self.assertIn("drill_out_of_range", errors, drc)
                else:
                    self.assertIn("Via[0-1]_700:350_um", ses.read_text(encoding="utf-8"))
                    self.assertEqual(errors, [], drc)

    def test_reduced_plane_window_routes_cleanly_in_kicad(self):
        self._require_router()
        self._require_kicad()
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            pcb = root / "plane_win.kicad_pcb"
            pcb.write_text(_four_layer_plane_window_pcb(), encoding="utf-8")
            dsn = root / "plane_win.dsn"
            rt.export_for_routing(str(pcb), str(dsn), keep_pours=True, reader=rt.BoardReader(True))
            # Inject the exact 2-vertex degenerate window form exported by KiCad 10.0.9 for i2c-moist-sensor.
            dsn_text = dsn.read_text(encoding="utf-8")
            needle = "(plane GND (polygon In2.Cu 0"
            self.assertIn(needle, dsn_text)
            idx = dsn_text.index(needle)
            close = dsn_text.index("))", idx) + 1
            patched = (
                dsn_text[:close]
                + " (window (polygon In2.Cu 0  15000 -10000  15000 -20000  15000 -10000))"
                + dsn_text[close:]
            )
            dsn.write_text(patched, encoding="utf-8")

            ses = root / "plane_win.ses"
            rep = root / "plane_win.route.json"
            proc = subprocess.run(
                [self.router, "--input", str(dsn), "--output", str(ses), "--report", str(rep),
                 "--verbose", "--threads", "1"],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("ignored zero-area plane window", proc.stderr)
            self.assertIn("15, -10", proc.stderr)

            routed_pcb = root / "plane_win.routed.kicad_pcb"
            rt.import_ses(str(pcb), str(ses), str(routed_pcb), reader=rt.BoardReader(True))
            unconn, drc = _drc_unconnected(self.kicad, routed_pcb, root / "plane_win.drc.json")
            self.assertEqual(unconn, 0, drc)
            err_types = [
                v["type"] for v in drc.get("violations", [])
                if v.get("severity") == "error" and v.get("type") != "lib_footprint_issues"
            ]
            self.assertEqual(err_types, [], drc)


if __name__ == "__main__":
    unittest.main()
