# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit, fixture, and live KiCad 10.0.9 IPC tests for Plan Item 278:
draw a guide path on a User.* layer in the editor and give it to the router.

Covers:
  - Selection validation (net, graphic lines, copper/non-User layer refusal, chaining).
  - Pre-route corridor preview (centerline, +/-0.500 mm half-width band, hard limit, SVG, UI).
  - Temporary router PCB generation (keeps source board and User.* guide untouched).
  - Obstacle fixture where the User.* guide goes around the longer side: guided route follows
    the longer side with 0 KiCad 10.0.9 DRC violations and 1t == 4t, while unguided control
    takes the shorter side.
  - Blocked-corridor fixture: departure report flags the departure with coordinates and cause.
  - Live KiCad 10.0.9 + Xvfb + kipy IPC flow: one Undo step restores copper cleanly and keeps
    the User.* guide line untouched on its layer (never converted to copper).
"""
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
PLUGIN = os.path.join(ROOT, "kicad_plugin", "hyperroute_ipc")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, PLUGIN)

import guide_path as gp  # noqa: E402
import hr_core  # noqa: E402
import hr_kicad  # noqa: E402
import hr_ui  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import session_copper as sc  # noqa: E402

try:
    import kipy  # noqa: F401
    HAVE_KIPY = True
except ImportError:
    HAVE_KIPY = False

try:
    import pcbnew  # noqa: F401
    HAVE_PCBNEW = True
except ImportError:
    HAVE_PCBNEW = False

REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"
ROUTER = os.environ.get("KR_ROUTER") or os.environ.get("HYPERROUTE") or kr.find_router(PLUGIN, os.environ)


def _kicad_pcb_fixture(
    *,
    obstacle_y0=8.0,
    obstacle_y1=13.5,
    guide_segments=(),
    extra_user_line=True,
    keepout_name="KO_OBS",
):
    """Build a valid KiCad 10 .kicad_pcb fixture with two pads on SIG and an obstacle between them."""
    lines = [
        "(kicad_pcb",
        "\t(version 20260206)",
        '\t(generator "pcbnew")',
        '\t(generator_version "10.0")',
        "\t(general",
        "\t\t(thickness 1.6)",
        "\t\t(legacy_teardrops no)",
        "\t)",
        '\t(paper "A4")',
        "\t(layers",
        '\t\t(0 "F.Cu" signal)',
        '\t\t(2 "B.Cu" signal)',
        '\t\t(5 "F.SilkS" user)',
        '\t\t(40 "Dwgs.User" user "User.Drawings")',
        '\t\t(44 "Edge.Cuts" user)',
        "\t)",
        "\t(setup",
        "\t\t(pad_to_mask_clearance 0)",
        "\t)",
        '\t(net 0 "")',
        '\t(net 1 "SIG")',
        '\t(net 2 "AUX")',
        "\t(gr_rect",
        "\t\t(start 0 0)",
        "\t\t(end 30 24)",
        "\t\t(stroke (width 0.1) (type solid))",
        '\t\t(layer "Edge.Cuts")',
        '\t\t(uuid "10000000-0000-4000-8000-000000000001")',
        "\t)",
        # Footprints for SIG at (4, 10) and (26, 10).
        '\t(footprint "Test:Pad1"',
        '\t\t(layer "F.Cu")',
        '\t\t(uuid "20000000-0000-4000-8000-000000000001")',
        "\t\t(at 4 10)",
        '\t\t(property "Reference" "P1" (at 0 -2 0) (layer "F.SilkS") '
        '(uuid "20000000-0000-4000-8000-000000000002") (effects (font (size 1 1) (thickness 0.15))))',
        '\t\t(property "Value" "PAD" (at 0 2 0) (layer "F.Fab") '
        '(uuid "20000000-0000-4000-8000-000000000003") (effects (font (size 1 1) (thickness 0.15))))',
        '\t\t(pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "F.Cu" "F.Mask" "F.Paste") '
        '(net 1 "SIG") (uuid "20000000-0000-4000-8000-000000000011"))',
        "\t)",
        '\t(footprint "Test:Pad1"',
        '\t\t(layer "F.Cu")',
        '\t\t(uuid "30000000-0000-4000-8000-000000000001")',
        "\t\t(at 26 10)",
        '\t\t(property "Reference" "P2" (at 0 -2 0) (layer "F.SilkS") '
        '(uuid "30000000-0000-4000-8000-000000000002") (effects (font (size 1 1) (thickness 0.15))))',
        '\t\t(property "Value" "PAD" (at 0 2 0) (layer "F.Fab") '
        '(uuid "30000000-0000-4000-8000-000000000003") (effects (font (size 1 1) (thickness 0.15))))',
        '\t\t(pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "F.Cu" "F.Mask" "F.Paste") '
        '(net 1 "SIG") (uuid "30000000-0000-4000-8000-000000000011"))',
        "\t)",
        # Keepout zone between P1 and P2 on both copper layers.
        "\t(zone",
        "\t\t(net 0)",
        '\t\t(net_name "")',
        '\t\t(layers "F.Cu" "B.Cu")',
        '\t\t(uuid "40000000-0000-4000-8000-000000000001")',
        '\t\t(name "%s")' % keepout_name,
        '\t\t(hatch edge 0.5)',
        "\t\t(keepout",
        "\t\t\t(tracks not_allowed)",
        "\t\t\t(vias not_allowed)",
        "\t\t\t(pads not_allowed)",
        "\t\t\t(copperpour not_allowed)",
        "\t\t\t(footprints not_allowed)",
        "\t\t)",
        "\t\t(polygon",
        "\t\t\t(pts",
        "\t\t\t\t(xy 11 %.3f) (xy 19 %.3f) (xy 19 %.3f) (xy 11 %.3f)"
        % (obstacle_y0, obstacle_y0, obstacle_y1, obstacle_y1),
        "\t\t\t)",
        "\t\t)",
        "\t)",
    ]
    for idx, (a, b) in enumerate(guide_segments, 1):
        lines.append(
            '\t(gr_line (start %.3f %.3f) (end %.3f %.3f) '
            '(stroke (width 0.15) (type solid)) (layer "Dwgs.User") '
            '(uuid "50000000-0000-4000-8000-00000000%04d"))'
            % (a[0], a[1], b[0], b[1], idx)
        )
    if extra_user_line:
        # Unrelated mechanical note line on User.Drawings to confirm write_guide_pcb isolates selection.
        lines.append(
            '\t(gr_line (start 1 1) (end 5 1) '
            '(stroke (width 0.15) (type solid)) (layer "Dwgs.User") '
            '(uuid "50000000-0000-4000-8000-000000009999"))'
        )
    lines.append(")")
    return "\n".join(lines) + "\n"


def _write_kicad_project(pcb_path):
    pro_path = os.path.splitext(pcb_path)[0] + ".kicad_pro"
    pro = {
        "board": {
            "design_settings": {
                "rules": {
                    "min_clearance": 0.2,
                    "min_copper_edge_clearance": 0.3,
                    "min_hole_clearance": 0.25,
                    "min_hole_to_hole": 0.25,
                    "min_track_width": 0.2,
                    "min_via_annular_width": 0.15,
                    "min_via_diameter": 0.6,
                }
            }
        },
        "net_settings": {
            "classes": [
                {
                    "name": "Default",
                    "clearance": 0.2,
                    "track_width": 0.25,
                    "via_diameter": 0.6,
                    "via_drill": 0.3,
                }
            ]
        },
    }
    with open(pro_path, "w", encoding="utf-8") as f:
        json.dump(pro, f, indent=2)
    return pro_path


def _sig_y_bounds_mm(dsn_text, ses_text):
    changes = sc.changes(dsn_text, ses_text)
    ys = []
    for item in changes["add"]:
        if item["kind"] == "track" and item["net"] == "SIG":
            ys.append(item["start"][1] / 1e6)
            ys.append(item["end"][1] / 1e6)
    return (min(ys), max(ys)) if ys else (None, None)


class GuidePathUnitTests(unittest.TestCase):
    def test_layer_helpers_and_mode_parsing(self):
        self.assertEqual(gp.canonical_user_layer("Dwgs.User"), "User.Drawings")
        self.assertEqual(gp.canonical_user_layer("User.Drawings"), "User.Drawings")
        self.assertEqual(gp.canonical_user_layer("Cmts.User"), "User.Comments")
        self.assertEqual(gp.canonical_user_layer("Eco1.User"), "User.Eco1")
        self.assertEqual(gp.canonical_user_layer("Eco2.User"), "User.Eco2")
        self.assertEqual(gp.canonical_user_layer("User.1"), "User.1")
        self.assertEqual(gp.canonical_user_layer("User.9"), "User.9")
        self.assertEqual(gp.canonical_user_layer("F.Cu"), "")
        self.assertEqual(gp.canonical_user_layer(None), "")
        self.assertTrue(gp.is_user_guide_layer("User.Drawings"))
        self.assertFalse(gp.is_user_guide_layer("Edge.Cuts"))
        self.assertTrue(gp.is_copper_layer_name("F.Cu"))
        self.assertTrue(gp.is_copper_layer_name("In1.Cu"))
        self.assertFalse(gp.is_copper_layer_name("User.Drawings"))
        self.assertFalse(gp.is_copper_layer_name(123))
        self.assertEqual(gp.user_layer_aliases("Dwgs.User"), {"Dwgs.User", "User.Drawings"})
        self.assertEqual(gp.user_layer_aliases("F.Cu"), set())
        self.assertEqual(gp.guide_mode_from_extra([]), "soft")
        self.assertEqual(gp.guide_mode_from_extra(["--guide-mode", "hard"]), "hard")
        self.assertEqual(gp.guide_mode_from_extra(["--guide-mode=hard"]), "hard")
        with self.assertRaises(gp.GuideSelectionError):
            gp.guide_mode_from_extra(["--guide-mode", "bad"])
        with self.assertRaises(gp.GuideSelectionError):
            gp.guide_mode_from_extra(["--guide-mode=bad"])

    def test_selection_validation_errors(self):
        line_ok = {"kind": "line", "layer": "User.Drawings", "start_mm": [0, 0], "end_mm": [10, 0], "id": "g1"}
        with self.assertRaisesRegex(gp.GuideSelectionError, "Select a net"):
            gp.validate_guide_selection(set(), [line_ok])
        with self.assertRaisesRegex(gp.GuideSelectionError, "only one net"):
            gp.validate_guide_selection({"A", "B"}, [line_ok])
        with self.assertRaisesRegex(gp.GuideSelectionError, "Select one or more graphic lines"):
            gp.validate_guide_selection({"SIG"}, [])
        with self.assertRaisesRegex(gp.GuideSelectionError, "copper layer F.Cu.*never converts"):
            gp.validate_guide_selection({"SIG"}, [{"kind": "line", "layer": "F.Cu", "start_mm": [0, 0], "end_mm": [5, 0]}])
        with self.assertRaisesRegex(gp.GuideSelectionError, "not a User\\.\\* guide layer"):
            gp.validate_guide_selection({"SIG"}, [{"kind": "line", "layer": "Edge.Cuts", "start_mm": [0, 0], "end_mm": [5, 0]}])
        with self.assertRaisesRegex(gp.GuideSelectionError, "different layers"):
            gp.validate_guide_selection({"SIG"}, [
                line_ok,
                {"kind": "line", "layer": "User.1", "start_mm": [10, 0], "end_mm": [20, 0]},
            ])
        with self.assertRaisesRegex(gp.GuideSelectionError, "not a line, arc, or polyline"):
            gp.validate_guide_selection({"SIG"}, [{"kind": "circle", "layer": "User.Drawings"}])
        with self.assertRaisesRegex(gp.GuideSelectionError, "do not form one connected path"):
            gp.validate_guide_selection({"SIG"}, [
                line_ok,
                {"kind": "line", "layer": "User.Drawings", "start_mm": [20, 5], "end_mm": [25, 5]},
            ])
        with self.assertRaisesRegex(gp.GuideSelectionError, "zero length"):
            gp.validate_guide_selection({"SIG"}, [{"kind": "line", "layer": "User.Drawings", "start_mm": [1, 1], "end_mm": [1, 1]}])
        with self.assertRaisesRegex(gp.GuideSelectionError, "Invalid guide mode"):
            gp.validate_guide_selection({"SIG"}, [line_ok], mode="strict")
        with self.assertRaisesRegex(gp.GuideSelectionError, "half-width"):
            gp.validate_guide_selection({"SIG"}, [line_ok], half_width_mm=0.0)
        with self.assertRaisesRegex(gp.GuideSelectionError, "Hard corridor limit"):
            gp.validate_guide_selection({"SIG"}, [line_ok], half_width_mm=0.5, hard_limit_mm=0.2)

    def test_chaining_arcs_polylines_and_corridor_preview(self):
        # Connected chain: line + 3-point arc + line (with small snap gap <= 0.05 mm).
        shapes = [
            {"kind": "line", "layer": "Dwgs.User", "start_mm": [4.0, 10.0], "end_mm": [4.0, 16.0], "id": "u1"},
            {"kind": "arc", "layer": "User.Drawings", "start_mm": [4.01, 16.0], "mid_mm": [6.0, 18.0], "end_mm": [8.0, 18.0], "id": "u2"},
            {"kind": "line", "layer": "User.Drawings", "start_mm": [8.0, 18.0], "end_mm": [26.0, 18.0], "id": "u3"},
        ]
        guide = gp.validate_guide_selection({"SIG"}, shapes, mode="hard")
        self.assertEqual(guide["net"], "SIG")
        self.assertEqual(guide["layer"], "User.Drawings")
        self.assertEqual(guide["mode"], "hard")
        self.assertEqual(guide["half_width_mm"], 0.5)
        self.assertEqual(guide["hard_limit_mm"], 1.0)
        self.assertEqual(guide["graphic_ids"], ["u1", "u2", "u3"])
        self.assertGreater(guide["total_length_mm"], 25.0)
        self.assertFalse(guide["closed"])

        # Collinear arc fallback & closed polyline path.
        self.assertEqual(len(gp.approximate_arc_3pt([0, 0], [5, 0], [10, 0])), 3)
        poly_guide = gp.validate_guide_selection(
            {"SIG"},
            [{"kind": "poly", "layer": "User.1", "points_mm": [[0, 0], [10, 0], [10, 10]], "closed": True}],
        )
        self.assertTrue(poly_guide["closed"])

        # Pre-route corridor preview + SVG + controller.
        preview = gp.build_corridor_preview(
            guide,
            board_name="demo",
            pads=[{"label": "P1-1", "net": "SIG", "x_mm": 4.0, "y_mm": 10.0},
                  {"label": "P3-1", "net": "OTHER", "x_mm": 15.0, "y_mm": 10.0}],
            existing_tracks=[{"start_mm": [0, 0], "end_mm": [2, 2], "net": "OTHER"}],
        )
        self.assertTrue(preview["corridor_polygon_mm"])
        self.assertTrue(preview["hard_polygon_mm"])
        ctrl = gp.GuideCorridorPreviewController(preview)
        self.assertEqual(ctrl.status, "open")
        summary = ctrl.format_summary()
        self.assertIn("SIG", summary)
        self.assertIn("+/-0.500 mm", summary)
        self.assertIn("hard limit +/-1.000 mm", summary)
        self.assertIn("never converted to copper", summary)
        svg = ctrl.svg()
        self.assertIn("guide-corridor-band", svg)
        self.assertIn("guide-hard-limit", svg)
        self.assertIn("guide-centerline", svg)
        self.assertEqual(ctrl.start(), "start")
        self.assertEqual(ctrl.cancel(), "cancelled")

    def test_write_guide_pcb_isolates_selected_guide_and_keeps_source_untouched(self):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "board.kicad_pcb")
            dst = os.path.join(d, "board.guide.kicad_pcb")
            src_text = _kicad_pcb_fixture(
                guide_segments=[([4, 10], [4, 18]), ([4, 18], [26, 18]), ([26, 18], [26, 10])],
                extra_user_line=True,
            )
            with open(src, "w", encoding="utf-8") as f:
                f.write(src_text)
            _write_kicad_project(src)
            guide = gp.validate_guide_selection(
                {"SIG"},
                [{"kind": "line", "layer": "Dwgs.User", "start_mm": [4, 10], "end_mm": [4, 18]},
                 {"kind": "line", "layer": "Dwgs.User", "start_mm": [4, 18], "end_mm": [26, 18]},
                 {"kind": "line", "layer": "Dwgs.User", "start_mm": [26, 18], "end_mm": [26, 10]}],
            )
            gp.write_guide_pcb(src, dst, guide)
            with open(src, encoding="utf-8") as f:
                self.assertEqual(f.read(), src_text)  # source untouched!
            with open(dst, encoding="utf-8") as f:
                out_text = f.read()
            self.assertNotIn("50000000-0000-4000-8000-000000009999", out_text)  # unrelated line stripped
            self.assertIn('(gr_text "net:SIG"', out_text)
            self.assertIn('(layer "User.Drawings")', out_text)
            self.assertTrue(os.path.exists(os.path.splitext(dst)[0] + ".kicad_pro"))

    def test_departure_report_extraction_and_fallback_formatting(self):
        guide = gp.validate_guide_selection(
            {"SIG"},
            [{"kind": "line", "layer": "User.Drawings", "start_mm": [4, 10], "end_mm": [26, 10]}],
            mode="hard",
        )
        # 1. Router-provided departure report.
        router_rep = {
            "guide_corridor_reports": [{
                "net": "SIG",
                "guide_layer": "User.Drawings",
                "mode": "hard",
                "half_width_mm": 0.5,
                "hard_limit_mm": 1.0,
                "max_deviation_mm": 2.4,
                "mean_deviation_mm": 0.8,
                "wire_samples_checked": 40,
                "stayed_in_corridor": False,
                "within_hard_limit": False,
                "departures": [{
                    "layer": "F.Cu",
                    "start_mm": [11.0, 10.6],
                    "peak_mm": [15.0, 7.6],
                    "end_mm": [19.0, 10.6],
                    "guide_nearest_mm": [15.0, 10.0],
                    "max_deviation_mm": 2.4,
                    "corridor_half_width_mm": 0.5,
                    "excess_mm": 1.9,
                    "cause": "keepout",
                    "blockers": ["keepout:KO_OBS"],
                    "detail": "Route left corridor by 1.900 mm at (15.000, 7.600) mm on F.Cu: keepout blocks the guide path.",
                }],
            }]
        }
        dep = gp.extract_guide_departure_report(router_rep, guide)
        self.assertEqual(dep["source"], "router")
        self.assertFalse(dep["stayed_in_corridor"])
        txt = gp.format_departure_report_text(dep)
        self.assertIn("left the +/-0.500 mm corridor", txt)
        self.assertIn("keepout blocks the guide path", txt)
        self.assertIn("not converted to copper", txt)

        # 2. Session-diff fallback when router report has no guide_corridor_reports.
        changes_out = {"add": [
            {"kind": "track", "net": "SIG", "layer": "F.Cu", "start": [4_000_000, 10_000_000], "end": [15_000_000, 12_500_000]},
            {"kind": "track", "net": "SIG", "layer": "F.Cu", "start": [15_000_000, 12_500_000], "end": [26_000_000, 10_000_000]},
        ]}
        dep_fb = gp.extract_guide_departure_report({}, guide, changes=changes_out)
        self.assertEqual(dep_fb["source"], "session_diff")
        self.assertFalse(dep_fb["stayed_in_corridor"])
        self.assertFalse(dep_fb["within_hard_limit"])
        self.assertGreaterEqual(len(dep_fb["departures"]), 1)

        # 3. Stayed inside corridor case.
        changes_in = {"add": [
            {"kind": "track", "net": "SIG", "layer": "F.Cu", "start": [4_000_000, 10_100_000], "end": [26_000_000, 10_100_000]},
        ]}
        dep_ok = gp.extract_guide_departure_report({}, guide, changes=changes_in)
        self.assertTrue(dep_ok["stayed_in_corridor"])
        self.assertIn("stayed inside the +/-0.500 mm corridor", gp.format_departure_report_text(dep_ok))

    def test_hr_core_and_ui_corridor_preview_flow(self):
        # Verify LogUi and WxUi corridor_preview + hr_core.run("route_guided_net", ...) flow.
        guide = gp.validate_guide_selection(
            {"SIG"},
            [{"kind": "line", "layer": "User.Drawings", "start_mm": [4, 10], "end_mm": [26, 10]}],
        )
        preview = gp.build_corridor_preview(
            guide,
            pads=[{"label": "P1-1", "net": "SIG", "x_mm": 4.0, "y_mm": 10.0},
                  {"label": "P3-1", "net": "AUX", "x_mm": 15.0, "y_mm": 15.0}],
            existing_tracks=[{"start_mm": [1, 1], "end_mm": [2, 2], "net": "AUX"}],
        )

        # LogUi logs corridor summary and starts cleanly.
        buf = io.StringIO()
        with tempfile.TemporaryDirectory() as d:
            log_ui = hr_ui.LogUi(path=os.path.join(d, "log.txt"), out=buf)
            ctrl = gp.GuideCorridorPreviewController(preview)
            self.assertEqual(log_ui.corridor_preview(ctrl), "start")
            self.assertIn("Guide corridor preview", buf.getvalue())

        # FakeWx exercises WxUi.corridor_preview + _draw_corridor_scene for Start and Cancel.
        for click_btn, expect_status in (("Start Route", "start"), ("Cancel", "cancelled"), (None, "cancelled")):
            class FakeWx:
                DEFAULT_DIALOG_STYLE, RESIZE_BORDER, STAY_ON_TOP = 1, 2, 4
                VERTICAL, HORIZONTAL, EXPAND, ALL = 1, 2, 4, 8
                ID_OK, ID_CANCEL = 5100, 5101
                EVT_PAINT, EVT_BUTTON = "paint", "button"
                PENSTYLE_SOLID, PENSTYLE_SHORT_DASH = 100, 103
                TRANSPARENT_BRUSH = "transparent"
                drawn_lines = 0
                drawn_circles = 0

                class App:
                    pass

                class Colour:
                    def __init__(self, r, g, b):
                        self.rgb = (r, g, b)

                class Pen:
                    def __init__(self, colour, width, style):
                        pass

                class Brush:
                    def __init__(self, colour):
                        pass

                class PaintDC:
                    def __init__(self, panel):
                        pass

                    def SetBackground(self, b):
                        pass

                    def Clear(self):
                        pass

                    def SetPen(self, p):
                        pass

                    def SetBrush(self, b):
                        pass

                    def DrawLine(self, x0, y0, x1, y1):
                        FakeWx.drawn_lines += 1

                    def DrawCircle(self, x, y, r):
                        FakeWx.drawn_circles += 1

                class BoxSizer:
                    def __init__(self, o):
                        pass

                    def Add(self, *args):
                        pass

                class StaticText:
                    def __init__(self, parent, label=""):
                        self.label = label

                class Panel:
                    def __init__(self, parent, size=(800, 320)):
                        self.paint_fn = None

                    def Bind(self, ev, fn):
                        if ev == FakeWx.EVT_PAINT:
                            self.paint_fn = fn

                    def GetClientSize(self):
                        return (800, 320)

                class Button:
                    def __init__(self, parent, bid, label):
                        self.label = label
                        parent._buttons[label] = self
                        self.fn = None

                    def Bind(self, ev, fn):
                        self.fn = fn

                class Dialog:
                    def __init__(self, parent, title="", size=(800, 500), style=0):
                        self._buttons = {}
                        self._canvas = None

                    def SetSizer(self, s):
                        pass

                    def EndModal(self, code):
                        pass

                    def ShowModal(self):
                        # Trigger paint handler and button click.
                        FakeWx._last_canvas.paint_fn(None)
                        if click_btn and click_btn in self._buttons:
                            self._buttons[click_btn].fn(None)

                    def Destroy(self):
                        pass

            orig_panel_init = FakeWx.Panel.__init__

            def _track_panel(self, parent, size=(800, 320)):
                orig_panel_init(self, parent, size)
                FakeWx._last_canvas = self

            FakeWx.Panel.__init__ = _track_panel
            wx_ui = hr_ui.WxUi(FakeWx)
            ctrl = gp.GuideCorridorPreviewController(preview)
            self.assertEqual(wx_ui.corridor_preview(ctrl), expect_status)
            self.assertGreater(FakeWx.drawn_lines, 5)
            self.assertGreaterEqual(FakeWx.drawn_circles, 2)

        # hr_core._strip_guide_flags removes duplicate guide flags while keeping others.
        self.assertEqual(
            hr_core._strip_guide_flags(["--guide-layer", "User.1", "--guide-mode=hard", "--threads", "2"]),
            ["--threads", "2"],
        )

    def test_hr_core_route_guided_net_cancel_and_apply_one_commit(self):
        with tempfile.TemporaryDirectory() as d:
            board_src = os.path.join(d, "src_board.kicad_pcb")
            with open(board_src, "w", encoding="utf-8") as f:
                f.write(_kicad_pcb_fixture(guide_segments=[([4, 10], [26, 10])]))
            fake_router = os.path.join(d, "fake_router.py")
            with open(fake_router, "w", encoding="utf-8") as f:
                f.write(
                    "import json, os, sys\n"
                    "a = sys.argv[1:]\n"
                    "opt = {a[i]: a[i + 1] for i in range(len(a) - 1) if a[i].startswith('--')}\n"
                    "with open(os.path.join(os.path.dirname(opt['--output']), 'argv.json'), 'w') as fh:\n"
                    "    json.dump(a, fh)\n"
                    "with open(opt['--output'], 'w') as fh:\n"
                    "    fh.write('(session s (routes (resolution um 10) (network_out (net SIG '\n"
                    "             '(wire (path F.Cu 2500 40000 -100000 260000 -100000))))))')\n"
                    "rep = {'connections': 1, 'connections_routed': 1, 'nets_complete': 1, 'nets_to_route': 1,\n"
                    "       'seconds': 0.01, 'notes': [], 'existing_violations': [],\n"
                    "       'guide_corridor_reports': [{'net': 'SIG', 'guide_layer': 'User.Drawings',\n"
                    "           'mode': 'soft', 'half_width_mm': 0.5, 'hard_limit_mm': 1.0,\n"
                    "           'max_deviation_mm': 0.0, 'mean_deviation_mm': 0.0,\n"
                    "           'wire_samples_checked': 10, 'stayed_in_corridor': True,\n"
                    "           'within_hard_limit': True, 'departures': []}]}\n"
                    "with open(opt['--report'], 'w') as fh:\n"
                    "    json.dump(rep, fh)\n"
                )

            class StandInLive:
                def __init__(self, nets, graphics):
                    self._nets = nets
                    self._graphics = graphics
                    self.commits = []
                    self.saved = 0

                def path(self):
                    return board_src

                def selection(self):
                    return set(self._nets), set()

                def selected_graphics(self):
                    return list(self._graphics)

                def fingerprint(self):
                    return "fp-1"

                def save_copy(self, p):
                    self.saved += 1
                    shutil.copyfile(board_src, p)

                def kicad_binary(self, name):
                    return None

                def has_pours(self):
                    return False

                def plan(self, changes):
                    return list(changes["add"]), list(changes["remove"]), []

                def apply(self, create, remove, msg):
                    self.commits.append((msg, len(create), len(remove)))
                    return len(create), len(remove)

            class CaptureUi(hr_ui.LogUi):
                def __init__(self, cancel_corridor=False):
                    super().__init__(path=os.path.join(d, "ui.log"), out=io.StringIO())
                    self.cancel_corridor = cancel_corridor
                    self.events = []

                def corridor_preview(self, controller):
                    self.events.append(("corridor_preview", controller.format_summary()))
                    return controller.cancel() if self.cancel_corridor else controller.start()

                def info(self, text):
                    self.events.append(("info", text))

            def fake_export(cmd, **kw):
                with open(cmd[4], "w", encoding="utf-8") as fh:
                    fh.write("(pcb x (resolution um 10) (network (net SIG (pins P1-1 P2-1))) (wiring))\n")
                return subprocess.CompletedProcess(cmd, 0, stdout='{"pour_nets": []}\n', stderr="")

            work = os.path.join(d, "work")
            os.makedirs(work)
            env = {"HYPERROUTE": fake_router, "HYPERROUTE_UI": "none", "HYPERROUTE_PREVIEW": "0"}
            graphics = [{"kind": "line", "layer": "User.Drawings", "start_mm": [4, 10], "end_mm": [26, 10]}]

            # 1. Invalid copper graphic raises Problem before saving or routing.
            bad_live = StandInLive({"SIG"}, [{"kind": "line", "layer": "F.Cu", "start_mm": [4, 10], "end_mm": [26, 10]}])
            real_router_command = kr.router_command

            def _py_router_cmd(router, *args, **kw):
                kind, argv = real_router_command(router, *args, **kw)
                return kind, [sys.executable, fake_router] + argv[1:]

            with mock.patch.object(hr_core.rt, "find_router", return_value=fake_router), \
                    mock.patch.object(hr_core.rt, "router_command", _py_router_cmd):
                with self.assertRaisesRegex(hr_core.Problem, "never converts"):
                    hr_core.run("route_guided_net", bad_live, CaptureUi(), env, work, runner=fake_export)
                self.assertEqual(bad_live.saved, 0)

                # 2. Cancelling pre-route corridor preview stops before saving/routing.
                cancel_live = StandInLive({"SIG"}, graphics)
                cancel_ui = CaptureUi(cancel_corridor=True)
                self.assertEqual(hr_core.run("route_guided_net", cancel_live, cancel_ui, env, work, runner=fake_export), 2)
                self.assertEqual(cancel_live.saved, 0)
                self.assertEqual(cancel_live.commits, [])
                self.assertEqual(cancel_ui.events[0][0], "corridor_preview")

                # 3. Confirming corridor preview routes and applies in ONE commit.
                live = StandInLive({"SIG"}, graphics)
                ui = CaptureUi(cancel_corridor=False)
                self.assertEqual(hr_core.run("route_guided_net", live, ui, env, work, runner=fake_export), 0)
            self.assertEqual(len(live.commits), 1)
            self.assertEqual(live.commits[0][0], "HyperRoute: Route guided net")
            with open(os.path.join(work, "argv.json"), encoding="utf-8") as f:
                argv = json.load(f)
            self.assertIn("--guide-layer", argv)
            self.assertIn("User.Drawings", argv)
            self.assertIn("--guide-mode", argv)
            self.assertIn("--pcb-in", argv)
            self.assertIn("--only-nets", argv)
            info_texts = [t for kind, t in ui.events if kind == "info"]
            self.assertTrue(any("stayed inside the +/-0.500 mm corridor" in t for t in info_texts))
            self.assertTrue(any("One Undo takes all of it back" in t for t in info_texts))

    def test_hr_kicad_selected_graphics_with_kipy_protobufs(self):
        if not HAVE_KIPY:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but kicad-python (kipy) is missing")
            self.skipTest("kicad-python (kipy) is not installed")
        from google.protobuf.any_pb2 import Any
        from kipy.proto.board import board_types_pb2
        from kipy.proto.common.commands import editor_commands_pb2

        def _pack(msg):
            a = Any()
            a.Pack(msg)
            return a

        seg = board_types_pb2.BoardGraphicShape()
        seg.id.value = "seg-1"
        seg.layer = board_types_pb2.BL_Dwgs_User
        seg.shape.segment.start.x_nm = 4_000_000
        seg.shape.segment.start.y_nm = 10_000_000
        seg.shape.segment.end.x_nm = 26_000_000
        seg.shape.segment.end.y_nm = 10_000_000

        arc = board_types_pb2.BoardGraphicShape()
        arc.id.value = "arc-1"
        arc.layer = board_types_pb2.BL_User_1
        arc.shape.arc.start.x_nm = 0
        arc.shape.arc.start.y_nm = 0
        arc.shape.arc.mid.x_nm = 1_000_000
        arc.shape.arc.mid.y_nm = 1_000_000
        arc.shape.arc.end.x_nm = 2_000_000
        arc.shape.arc.end.y_nm = 0

        poly = board_types_pb2.BoardGraphicShape()
        poly.id.value = "poly-1"
        poly.layer = board_types_pb2.BL_Dwgs_User
        pwh = poly.shape.polygon.polygons.add()
        pwh.outline.closed = False
        n0 = pwh.outline.nodes.add()
        n0.point.x_nm = 0
        n0.point.y_nm = 0
        n1 = pwh.outline.nodes.add()
        n1.arc.start.x_nm = 1_000_000
        n1.arc.start.y_nm = 0
        n1.arc.mid.x_nm = 2_000_000
        n1.arc.mid.y_nm = 1_000_000
        n1.arc.end.x_nm = 3_000_000
        n1.arc.end.y_nm = 0

        circ = board_types_pb2.BoardGraphicShape()
        circ.id.value = "circ-1"
        circ.layer = board_types_pb2.BL_F_Cu
        circ.shape.circle.center.x_nm = 5_000_000
        circ.shape.circle.center.y_nm = 5_000_000

        trk = board_types_pb2.Track()
        trk.id.value = "trk-1"

        resp = editor_commands_pb2.SelectionResponse()
        for m in (seg, arc, poly, circ, trk):
            resp.items.append(_pack(m))

        layer_names = {
            board_types_pb2.BL_Dwgs_User: "User.Drawings",
            board_types_pb2.BL_User_1: "User.1",
            board_types_pb2.BL_F_Cu: "F.Cu",
        }

        class FakeClient:
            def send(self, command, response_cls):
                return resp

        class FakeBoard:
            document = board_types_pb2.BoardGraphicShape().id  # unused stub
            client = FakeClient()

            def get_layer_name(self, lid):
                return layer_names[lid]

        class FakeKiCad:
            def get_board(self):
                return FakeBoard()

        # Bypass CopyFrom on document by replacing _raw directly on LiveBoard.
        live = hr_kicad.LiveBoard(FakeKiCad())
        live._raw = lambda cmd, cls: resp.items
        got = live.selected_graphics()
        self.assertEqual([g["id"] for g in got], ["seg-1", "arc-1", "poly-1", "circ-1"])
        self.assertEqual(got[0]["kind"], "line")
        self.assertFalse(got[0]["is_copper"])
        self.assertEqual(got[1]["kind"], "arc")
        self.assertEqual(got[2]["kind"], "poly")
        self.assertEqual(len(got[2]["points_mm"]), 4)
        self.assertEqual(got[3]["kind"], "circle")
        self.assertTrue(got[3]["is_copper"])


class GuidePathLiveKiCadTests(unittest.TestCase):
    def _require_live_tools(self):
        missing = []
        if not ROUTER or not os.path.isfile(ROUTER):
            missing.append("KR_ROUTER")
        if not HAVE_PCBNEW:
            missing.append("pcbnew")
        if not shutil.which("kicad-cli"):
            missing.append("kicad-cli")
        if missing:
            msg = "missing live tools: " + ", ".join(missing)
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but " + msg)
            self.skipTest(msg)

    def _run_route_and_drc(self, d, pcb_path, *, guide_pcb=None, guide_layer=None, guide_mode="soft", threads=1, tag="run"):
        sub = os.path.join(d, tag)
        os.makedirs(sub, exist_ok=True)
        dsn = os.path.join(sub, "board.dsn")
        ses = os.path.join(sub, "board.ses")
        rep = os.path.join(sub, "board.route.json")
        routed_pcb = os.path.join(sub, "board.routed.kicad_pcb")
        kr.export_for_routing(pcb_path, dsn, keep_pours=True)
        notes = []
        rules = kr.project_rules(pcb_path, notes)
        extra = ["--threads", str(threads), "--grid-um", "200", "--only-nets", "SIG"]
        if guide_pcb and guide_layer:
            extra += ["--pcb-in", guide_pcb, "--guide-layer", guide_layer, "--guide-mode", guide_mode]
        _, cmd = kr.router_command(ROUTER, dsn, ses, rep, rules, extra)
        done = kr.run_hidden(cmd, capture_output=True, text=True, timeout=180)
        self.assertEqual(done.returncode, 0, done.stderr + done.stdout)
        kr.import_ses(pcb_path, ses, routed_pcb)
        kr.copy_project_rules(pcb_path, routed_pcb)
        drc = kr.drc(routed_pcb, os.path.join(sub, "board.drc.json"), refill=True)
        with open(dsn, encoding="utf-8") as f:
            dsn_text = f.read()
        with open(ses, encoding="utf-8") as f:
            ses_text = f.read()
        with open(rep, encoding="utf-8") as f:
            report = json.load(f)
        return dsn_text, ses_text, report, drc, done.stdout

    def test_live_obstacle_longer_side_guide_vs_shorter_unguided_control(self):
        self._require_live_tools()
        with tempfile.TemporaryDirectory() as d:
            # Obstacle y in [8.0, 13.5]: top side (y ~ 7.0) is shorter than bottom side (y = 18.0).
            guide_segs = [([4.0, 10.0], [4.0, 18.0]), ([4.0, 18.0], [26.0, 18.0]), ([26.0, 18.0], [26.0, 10.0])]
            pcb_path = os.path.join(d, "longer_side.kicad_pcb")
            with open(pcb_path, "w", encoding="utf-8") as f:
                f.write(_kicad_pcb_fixture(obstacle_y0=8.0, obstacle_y1=13.5, guide_segments=guide_segs))
            _write_kicad_project(pcb_path)

            # 1. Unguided control takes the shorter top side around the obstacle.
            c_dsn, c_ses, _, c_drc, _ = self._run_route_and_drc(d, pcb_path, threads=1, tag="control")
            self.assertEqual(c_drc["violations"], 0, c_drc)
            self.assertEqual(c_drc["unconnected"], 0)
            c_ymin, c_ymax = _sig_y_bounds_mm(c_dsn, c_ses)
            self.assertIsNotNone(c_ymin)
            self.assertLess(c_ymin, 8.5, "unguided control should detour above obstacle (shorter side)")
            self.assertLess(c_ymax, 14.0, "unguided control should not take the long bottom detour")

            # 2. Guided route follows the longer bottom side, 0 KiCad 10.0.9 DRC violations, 1t == 4t.
            guide = gp.validate_guide_selection(
                {"SIG"},
                [{"kind": "line", "layer": "User.Drawings", "start_mm": a, "end_mm": b} for a, b in guide_segs],
            )
            guide_pcb = gp.write_guide_pcb(pcb_path, os.path.join(d, "longer_side.guide.kicad_pcb"), guide)
            g1_dsn, g1_ses, g1_rep, g1_drc, _ = self._run_route_and_drc(
                d, pcb_path, guide_pcb=guide_pcb, guide_layer="User.Drawings", threads=1, tag="guided_1t"
            )
            self.assertEqual(g1_drc["violations"], 0, g1_drc)
            self.assertEqual(g1_drc["unconnected"], 0)
            self.assertEqual(g1_rep.get("guide_polylines_applied"), 1)
            g_ymin, g_ymax = _sig_y_bounds_mm(g1_dsn, g1_ses)
            self.assertIsNotNone(g_ymax)
            self.assertGreaterEqual(g_ymax, 16.5, "guided route must follow the longer bottom guided side")
            self.assertGreaterEqual(g_ymin, 9.0, "guided route must not cut across the shorter top side")

            # Determinism: 1t == 4t byte-identical .ses.
            _, g4_ses, _, g4_drc, _ = self._run_route_and_drc(
                d, pcb_path, guide_pcb=guide_pcb, guide_layer="User.Drawings", threads=4, tag="guided_4t"
            )
            self.assertEqual(g1_ses, g4_ses, "guided route must be deterministic across 1 and 4 threads")
            self.assertEqual(g4_drc["violations"], 0)

    def test_live_blocker_forces_corridor_departure_and_reports_cause(self):
        self._require_live_tools()
        with tempfile.TemporaryDirectory() as d:
            # Straight guide line through a keepout zone blocking y in [8.0, 12.0], x in [11, 19].
            guide_segs = [([4.0, 10.0], [26.0, 10.0])]
            pcb_path = os.path.join(d, "blocked_corridor.kicad_pcb")
            with open(pcb_path, "w", encoding="utf-8") as f:
                f.write(_kicad_pcb_fixture(
                    obstacle_y0=8.0, obstacle_y1=12.0, guide_segments=guide_segs, keepout_name="KO_MID"
                ))
            _write_kicad_project(pcb_path)
            guide = gp.validate_guide_selection(
                {"SIG"},
                [{"kind": "line", "layer": "User.Drawings", "start_mm": [4.0, 10.0], "end_mm": [26.0, 10.0]}],
            )
            guide_pcb = gp.write_guide_pcb(pcb_path, os.path.join(d, "blocked_corridor.guide.kicad_pcb"), guide)
            _, ses1, rep1, drc1, stdout1 = self._run_route_and_drc(
                d, pcb_path, guide_pcb=guide_pcb, guide_layer="User.Drawings", threads=1, tag="dep_1t"
            )
            self.assertEqual(drc1["violations"], 0, drc1)
            self.assertEqual(drc1["unconnected"], 0)
            dep = gp.extract_guide_departure_report(rep1, guide)
            self.assertEqual(dep["source"], "router")
            self.assertFalse(dep["stayed_in_corridor"])
            self.assertGreaterEqual(len(dep["departures"]), 1)
            self.assertEqual(dep["departures"][0]["cause"], "keepout")
            self.assertGreater(dep["departures"][0]["excess_mm"], 1.0)
            self.assertIn("guide corridor (SIG, User.Drawings):", stdout1)
            formatted = gp.format_departure_report_text(dep)
            self.assertIn("keepout", formatted)
            self.assertIn("not converted to copper", formatted)

            # Determinism 1t == 4t.
            _, ses4, _, _, _ = self._run_route_and_drc(
                d, pcb_path, guide_pcb=guide_pcb, guide_layer="User.Drawings", threads=4, tag="dep_4t"
            )
            self.assertEqual(ses1, ses4)

    def test_live_kicad_ipc_guided_route_one_undo_keeps_user_guide_intact(self):
        missing = []
        if not ROUTER or not os.path.isfile(ROUTER):
            missing.append("KR_ROUTER")
        if not HAVE_PCBNEW:
            missing.append("pcbnew")
        if not HAVE_KIPY:
            missing.append("kipy")
        if not shutil.which("Xvfb") or not shutil.which("pcbnew") or not shutil.which("kicad-cli"):
            missing.append("Xvfb/pcbnew/kicad-cli")
        if missing:
            msg = "missing live KiCad IPC tools: " + ", ".join(missing)
            if REQUIRE_LIVE and sys.platform.startswith("linux"):
                self.fail("KR_REQUIRE_LIVE=1 but " + msg)
            self.skipTest(msg)

        import ipc_headless_check as ihc
        from kipy.proto.board import board_types_pb2
        from kipy.proto.common.commands import editor_commands_pb2
        from kipy.proto.common.types import KiCadObjectType

        with tempfile.TemporaryDirectory() as d:
            out_dir = os.path.join(d, "ipc")
            os.makedirs(out_dir)
            guide_segs = [([4.0, 10.0], [4.0, 18.0]), ([4.0, 18.0], [26.0, 18.0]), ([26.0, 18.0], [26.0, 10.0])]
            pcb_path = os.path.join(d, "live_guided.kicad_pcb")
            with open(pcb_path, "w", encoding="utf-8") as f:
                f.write(_kicad_pcb_fixture(
                    obstacle_y0=8.0, obstacle_y1=13.5, guide_segments=guide_segs, extra_user_line=False
                ))
            _write_kicad_project(pcb_path)

            ed = ihc.Editor(pcb_path, out_dir)
            ed.start()
            try:
                def user_drawings_shapes():
                    cmd = editor_commands_pb2.GetItems()
                    cmd.header.document.CopyFrom(ed.board.document)
                    cmd.types.append(KiCadObjectType.KOT_PCB_SHAPE)
                    shapes = []
                    for it in ed.board.client.send(cmd, editor_commands_pb2.GetItemsResponse).items:
                        if it.type_url.endswith(".BoardGraphicShape"):
                            bgs = board_types_pb2.BoardGraphicShape()
                            it.Unpack(bgs)
                            if ed.board.get_layer_name(bgs.layer) in ("Dwgs.User", "User.Drawings"):
                                shapes.append(bgs)
                    return shapes

                before_copper = ed.copper()
                self.assertEqual(ihc.count(before_copper), 0)
                before_guides = user_drawings_shapes()
                self.assertEqual(len(before_guides), 3)

                # Select footprint P1 (for net SIG) AND the 3 User.Drawings guide line segments.
                fp_p1 = ed.footprint("P1")
                ed.board.clear_selection()
                sel_cmd = editor_commands_pb2.AddToSelection()
                sel_cmd.header.document.CopyFrom(ed.board.document)
                sel_cmd.items.append(fp_p1.id)
                for bgs in before_guides:
                    sel_cmd.items.append(bgs.id)
                ed.board.client.send(sel_cmd, editor_commands_pb2.SelectionResponse)

                # Run the plugin action script exactly as KiCad launches it.
                work = os.path.join(out_dir, "work_route_guided_net")
                env = dict(
                    os.environ,
                    KICAD_API_SOCKET=ed.socket,
                    HYPERROUTE=ROUTER,
                    HYPERROUTE_UI="none",
                    HYPERROUTE_PREVIEW="0",
                    HYPERROUTE_WORKDIR=work,
                    HYPERROUTE_ARGS="--grid-um 200 --threads 1",
                )
                env.pop("KICAD_API_TOKEN", None)
                done = kr.run_hidden(
                    [sys.executable, os.path.join(PLUGIN, "route_guided_net.py")],
                    capture_output=True,
                    text=True,
                    env=env,
                    timeout=300,
                )
                self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
                self.assertIn("Guide corridor preview", done.stdout)
                self.assertIn("Guide line stayed on User.Drawings and was not converted to copper.", done.stdout)

                # Copper arrived on SIG along the longer bottom guided side, 0 DRC violations, 0 opens.
                after_copper = ed.copper()
                self.assertIn("SIG", after_copper)
                self.assertGreater(len(after_copper["SIG"]), 0)
                max_y_mm = max(max(seg[3], seg[5]) for seg in after_copper["SIG"] if seg[0] == "track") / 1e6
                self.assertGreaterEqual(max_y_mm, 16.5, "live IPC guided route must follow longer bottom side")

                routed_copy = ed.save_copy("live_guided_after.kicad_pcb")
                drc = kr.drc(routed_copy, os.path.join(out_dir, "live_guided.drc.json"), refill=True)
                self.assertEqual(drc["violations"], 0, drc)
                self.assertEqual(drc["unconnected"], 0)

                # The User.Drawings guide lines remain intact on User.Drawings (never converted to copper).
                after_guides = user_drawings_shapes()
                self.assertEqual(len(after_guides), 3)
                self.assertEqual(
                    sorted(g.id.value for g in after_guides),
                    sorted(g.id.value for g in before_guides),
                )

                # ONE Undo restores the board cleanly to zero copper while keeping the User.Drawings guide intact!
                ed.undo()
                self.assertEqual(ed.copper(), before_copper)
                self.assertEqual(len(user_drawings_shapes()), 3)

                # ONE Redo restores the exact guided copper!
                ed.redo()
                self.assertEqual(ed.copper(), after_copper)
                self.assertEqual(len(user_drawings_shapes()), 3)
            finally:
                ed.stop()


if __name__ == "__main__":
    unittest.main()
