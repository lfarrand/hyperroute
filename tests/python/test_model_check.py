# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 455. Independent board positions and local model faces."""
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
import json
import math
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import model_check as mc


def board(back=False, hole=False, offset="0 0 0", scale="1 1 1", rotate="0 0 0"):
    side = "B" if back else "F"
    angle = 90 if back else 0
    pads = []
    for n, (x, y) in enumerate(((-1, 0), (1, 0), (1, 2)), 1):
        pos = f"(at {x} {y if back else -y} {angle})"
        shape = (f'thru_hole circle {pos} (size 1 1) (drill 0.9) (layers "*.Cu" "*.Mask")'
                 if hole else f'smd rect {pos} (size 0.6 0.4) (layers "{side}.Cu")')
        pads.append(f'(pad "{n}" {shape})')
    return f"""(kicad_pcb (general (thickness 1.6))
      (footprint "Connector" (layer "{side}.Cu") (at 20 30 {angle})
        (property "Reference" "J1") {" ".join(pads)}
        (model "part.step" (offset (xyz {offset})) (scale (xyz {scale})) (rotate (xyz {rotate})))))"""


def model(hole=False, shift=0, tip_dx=0, tip_z=-2, factor=1, width=.4, rise=0, tip_rise=0):
    lines = ["# Local mesh", "o Header"]
    count = 0

    def rect(x, y, z, w, h, up, tilt=0):
        nonlocal count
        for dx, dy in ((-1, -1), (-1, 1), (1, 1), (1, -1)):
            lines.append(f"v {(x+shift+dx*w/2)*factor} {(y+dy*h/2)*factor} {(z+dy*tilt/2)*factor}")
        ids = list(range(count+1, count+5))
        lines.append("f " + " ".join(map(str, reversed(ids) if up else ids)))
        count += 4

    for x, y in ((-1, 0), (1, 0), (1, 2)):
        rect(x, y, 0, width, .2, hole, rise if x < 0 else 0)
    rect(0, 1, 3, 4, 4, True)
    if hole:
        for x, y in ((-1, 0), (1, 0), (1, 2)):
            rect(x+tip_dx, y, tip_z, width, .2, False, tip_rise if x < 0 else 0)
    return "\n".join(lines)


def mapping(hole=False):
    limits = {key: {"source": "Fixture drawing, sheet 1", "value": .01}
              for key in ("position_mm", "seat_mm", "axis_mm", "area_mm2", "height_mm")}
    terminals = {str(i): {"face": i, "area_mm2": .08} for i in (1, 2, 3)}
    if hole:
        for i in (1, 2, 3):
            terminals[str(i)]["tip"] = i+4
    return dict(units="mm", tolerances=limits, pin_one=1, body_top=4, height_mm=3, terminals=terminals)


class ModelCheck(unittest.TestCase):
    def test_front_and_rotated_back(self):
        for back in (False, True):
            result = mc.audit(board(back), "J1", model(), mapping())
            self.assertEqual(result["status"], "match", result)
            a, b, c, body = result["checks"]
            self.assertEqual(a["target"]["center"], (20, 31) if back else (19, 30))
            self.assertEqual(c["target"]["center"], (22, 29) if back else (21, 28))
            self.assertAlmostEqual(body["height_mm"], 3)
            self.assertAlmostEqual(body["expected_z"], -4.6 if back else 3)
            for row in (a, b, c):
                self.assertAlmostEqual(row["area_mm2"], .08)
                self.assertAlmostEqual(row["projected_area_mm2"], .08)
                self.assertAlmostEqual(row["overlap_mm2"], .08)
                self.assertAlmostEqual(row["offset_mm"], 0)

    def test_tilted_face_and_tip_have_independent_physical_areas(self):
        expected = .4 * math.hypot(.2, .08)
        for back in (False, True):
            for hole, tip in ((False, False), (True, False), (True, True)):
                with self.subTest(back=back, hole=hole, tip=tip):
                    spec = mapping(hole)
                    spec["tolerances"]["seat_mm"]["value"] = .05
                    spec["tolerances"]["area_mm2"]["value"] = .001
                    mesh = model(hole, rise=0 if tip else .08, tip_rise=.08 if tip else 0)
                    result = mc.audit(board(back, hole), "J1", mesh, spec)
                    self.assertEqual(result["status"], "mismatch")
                    row = result["checks"][0]
                    self.assertEqual(row["errors"], ["pin tip area" if tip else "terminal area"])
                    self.assertAlmostEqual(row["area_mm2"], .08 if tip else expected)
                    self.assertAlmostEqual(row["projected_area_mm2"], .08)
                    if hole:
                        self.assertAlmostEqual(row["tip_area_mm2"], expected if tip else .08)
                        self.assertAlmostEqual(row["tip_projected_area_mm2"], .08)
                    else:
                        self.assertAlmostEqual(row["overlap_mm2"], .08)
                    html = mc.sections(result)
                    self.assertEqual(html.count("<svg"), 2)
                    self.assertIn("Side · X / Z" if back else "Side · Y / Z", html)

    def test_tilt_and_scale_with_correct_area(self):
        for back in (False, True):
            spec = mapping()
            spec["height_mm"] = 6
            spec["tolerances"]["seat_mm"]["value"] = .09
            spec["tolerances"]["area_mm2"]["value"] = .001
            spec["terminals"]["1"]["area_mm2"] = .4 * math.hypot(.2, .16)
            result = mc.audit(board(back, scale="1 1 2"), "J1", model(rise=.08), spec)
            self.assertEqual(result["status"], "match", result)
            self.assertAlmostEqual(result["checks"][0]["overlap_mm2"], .08)

    def test_invalid_faces_cannot_pass_with_loose_limits(self):
        spec = mapping(True)
        for limit in spec["tolerances"].values():
            limit["value"] = 10
        for old, new in (("v -1.2 -0.1 0.0", "v -1.2 -0.1 .03"),
                         ("v -1.2 -0.1 -2.0", "v -1.2 -0.1 -1.96"),
                         ("f 4 3 2 1", "f 4 3 2 1 2"),
                         ("f 4 3 2 1", "f 4 2 3 1")):
            mesh = model(True).replace(old, new)
            self.assertNotEqual(mesh, model(True))
            row = mc.audit(board(hole=True), "J1", mesh, spec)["checks"][0]
            self.assertTrue(any("invalid" in error for error in row["errors"]), row)
        crossed = [(0, 0, 0), (3, 2, 0), (0, 2, 0), (1, 0, 0)]
        folded = [(2, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0), (0, 0, 0)]
        for points in (crossed, folded):
            self.assertIsNone(mc.face_area(points))
        warped = model(True).replace("v -2.0 -1.0 3.0", "v -2.0 -1.0 3.03")
        self.assertIn("invalid body face", mc.audit(board(hole=True), "J1", warped, spec)["checks"][-1]["errors"])
        reversed_tip = model(True).replace("f 17 18 19 20", "f 20 19 18 17")
        row = mc.audit(board(hole=True), "J1", reversed_tip, spec)["checks"][0]
        self.assertEqual(row["errors"], ["pin tip orientation"])

    def test_rigid_tilt_preserves_area_and_concave_faces(self):
        # A 3-4-5 rotation of the model changes the projection of an L-shaped face.
        points = [(0, 0, 0), (2, 0, 0), (2, 1, 0), (1, 1, 0), (1, 2, 0), (0, 2, 0)]
        for back in (False, True):
            root, part, layer = mc.footprint(board(back, rotate="36.86989764584402 0 0"), "J1")
            xy, _, side, surface, _ = mc.placement(root, part, layer)
            transform, _ = mc.model_transform(part, xy, side, surface, 1)
            face = [transform(p) for p in points]
            self.assertAlmostEqual(mc.face_area(face), 3)
            self.assertAlmostEqual(mc.area_center(face)[0], -side*2.4)

    def test_kicad_rotation_order(self):
        # KiCad 10.0.9 GLB export, XYZ model rotation (10,20,30) and (2,3,4) offset.
        # Convert its right-handed X,Z,-Y scene to board X,Y,Z at nominal surfaces.
        for back in (False, True):
            root, part, layer = mc.footprint(board(back, rotate="10 20 30", offset="2 3 4"), "J1")
            xy, _, side, surface, _ = mc.placement(root, part, layer)
            transform, _ = mc.model_transform(part, xy, side, surface, 1)
            self.assertEqual(transform((0, 0, 0)), (23, 28, -5.6) if back else (22, 27, 4))
            expected = ((23-.46984631, 28-.81379768, -5.6-.34202014) if back
                        else (22+.81379768, 27+.46984631, 4+.34202014))
            for actual, value in zip(transform((1, 0, 0)), expected):
                self.assertAlmostEqual(actual, value)

    def test_offset_header_and_drill_checks(self):
        for back in (False, True):
            pcb = board(back, True, offset="3 0 0")
            for kwargs, error in (({}, None), (dict(tip_dx=.04), "drill axis"),
                                  (dict(tip_z=-1), "pin depth"), (dict(width=.9), "pin outside drill")):
                result = mc.audit(pcb, "J1", model(True, shift=-3, **kwargs), mapping(True))
                self.assertEqual(result["status"], "mismatch" if error else "match")
                for row in result["checks"][:3]:
                    if error:
                        self.assertIn(error, row["errors"])
                    else:
                        self.assertAlmostEqual(math.dist(row["tip_center"], row["target"]["center"]), 0)
                if error:
                    self.assertEqual(mc.sections(result).count("<svg"), 6)
                    if back and error == "drill axis":
                        self.assertIn("Side · Y / Z", mc.sections(result))
        wrong = mc.audit(board(hole=True), "J1", model(True, shift=-3), mapping(True))
        self.assertIn("drill axis", wrong["checks"][0]["errors"])

    def test_reversed_connector_and_pin_one(self):
        result = mc.audit(board(rotate="0 0 180"), "J1", model(), mapping())
        self.assertEqual(result["checks"][0]["center"], (21, 30))
        self.assertIn("contact center", result["checks"][0]["errors"])
        self.assertIn("pin one", result["checks"][0]["errors"])
        self.assertIn("contact overlap", result["checks"][1]["errors"])
        spec = mapping()
        spec["pin_one"] = 2
        rows = mc.audit(board(), "J1", model(), spec)["checks"]
        self.assertEqual([r["pad"] for r in rows if "pin one" in r["errors"]], ["1", "2"])

    def test_mirror_is_never_a_valid_back_side(self):
        for back in (False, True):
            for scale in ("-1 1 1", "1 -1 1", "1 1 -1"):
                rows = mc.audit(board(back, scale=scale), "J1", model(), mapping())["checks"]
                self.assertTrue(all("negative scale (mirror)" in r["errors"] for r in rows[:3]))
        flipped = model().replace("f 1 2 3 4", "f 4 3 2 1")
        self.assertIn("mirror or wrong face orientation", mc.audit(board(), "J1", flipped, mapping())["checks"][0]["errors"])

    def test_scale_units_contact_and_height(self):
        spec = mapping()
        spec["units"] = "in"
        self.assertEqual(mc.audit(board(), "J1", model(factor=1/25.4), spec)["status"], "match")
        result = mc.audit(board(scale="1 1.5 2", offset="0 0 .1"), "J1", model(), mapping())
        self.assertIn("body height", result["checks"][3]["errors"])
        self.assertIn("terminal area", result["checks"][0]["errors"])
        self.assertIn("contact height", result["checks"][0]["errors"])
        shifted = mc.audit(board(offset=".2 0 0"), "J1", model(), mapping())
        self.assertAlmostEqual(shifted["checks"][0]["overlap_mm2"], .06)
        self.assertIn("contact overlap", shifted["checks"][0]["errors"])

    def test_curved_contact_edges(self):
        # A centered 0.4 x 0.2 face covers the complete pad in each case.
        for shape, width, radius in (("roundrect", .4, .05), ("circle", .2, .1), ("oval", .4, .1)):
            pcb = board(True).replace("smd rect", "smd " + shape).replace("(size 0.6 0.4)", f"(size {width} 0.2)")
            if shape == "roundrect":
                pcb = pcb.replace("(size ", "(roundrect_rratio 0.25) (size ")
            result = mc.audit(pcb, "J1", model(), mapping())
            expected = width*.2 - (4-math.pi)*radius**2
            self.assertAlmostEqual(result["checks"][0]["overlap_mm2"], expected)
            self.assertEqual(result["status"], "mismatch" if shape == "circle" else "match")
        # Only the right half of the disk lies under the terminal.
        pcb = board(offset=".2 0 0").replace("smd rect", "smd circle").replace("(size 0.6 0.4)", "(size .2 .2)")
        result = mc.audit(pcb, "J1", model(), mapping())
        self.assertAlmostEqual(result["checks"][0]["overlap_mm2"], .005*math.pi)
        self.assertIn("contact overlap", mc.sections(result))
        # A strip crosses both sides of the disk at y = +/-0.1.
        pcb = pcb.replace("(size .2 .2)", "(size .4 .4)").replace("(xyz .2 0 0)", "(xyz 0 0 0)")
        strip = mc.audit(pcb, "J1", model(), mapping())["checks"][0]["overlap_mm2"]
        self.assertAlmostEqual(strip, 2*(.1*math.sqrt(.03)+.04*math.pi/6))

    def test_contact_limit_includes_size_and_offset(self):
        spec = mapping()
        spec["tolerances"]["position_mm"]["value"] = .2
        result = mc.audit(board(offset=".16 0 0"), "J1", model(width=.36), spec)
        row = result["checks"][0]
        self.assertAlmostEqual(row["area_mm2"], .072)
        self.assertAlmostEqual(row["overlap_mm2"], .064)
        self.assertEqual(row["errors"], ["contact overlap"])

    def test_absent_or_partial_evidence(self):
        for spec in (None, {}, {"terminals": {}}):
            self.assertEqual(mc.audit(board().replace("rect", "custom"), "J1", model(), spec)["status"], "unknown")
        spec = mapping()
        del spec["terminals"]["2"]
        spec["terminals"]["3"]["face"] = 7
        spec["terminals"]["<4>"] = dict(face=3, area_mm2=.08)
        spec["body_top"] = 8
        report = mc.audit(board(), "J1", model(), spec)
        self.assertEqual(report["status"], "mismatch")
        self.assertEqual([r["errors"] for r in report["checks"]],
                         [[], ["missing terminal"], ["missing face"], ["missing pad"], ["missing body face"]])
        self.assertIn("Pad &lt;4&gt;", mc.sections(report))
        result = mc.audit(board(hole=True), "J1", model(True).rsplit("f ", 1)[0], mapping(True))
        self.assertIn("missing pin tip", result["checks"][2]["errors"])

    def test_invalid_evidence(self):
        duplicate = board().replace("(scale ", "(scale (xyz 1 1 1)) (scale ")
        with self.assertRaisesRegex(ValueError, "Ambiguous model scale"):
            mc.audit(duplicate, "J1", model(), mapping())
        for units in ("", "mil"):
            with self.assertRaises(ValueError):
                mc.audit(board(), "J1", model(), dict(mapping(), units=units))
        for key, value in (("source", "  "), ("value", -1), ("value", True), ("value", math.inf)):
            spec = mapping()
            spec["tolerances"]["axis_mm"][key] = value
            with self.assertRaises(ValueError):
                mc.audit(board(), "J1", model(), spec)
        with self.assertRaises(ValueError):
            mc.audit(board(), "J1", model(), dict(mapping(), body_top=1))
        for data in ("v 1 2", "f 1 2 3", "v nan 1 2", "l 1 2"):
            with self.assertRaises(ValueError):
                mc.read_obj(data)

    def test_face_identity_and_body_orientation(self):
        # Neither a plausible height nor a contact marked as body proves the fit.
        inverted = model().replace("f 16 15 14 13", "f 13 14 15 16")
        body = mc.audit(board(), "J1", inverted, mapping())["checks"][-1]
        self.assertEqual(body["errors"], ["wrong body face orientation"])
        no_one = board().replace('(pad "1"', '(pad "4"')
        report = mc.audit(no_one, "J1", model(), mapping())
        self.assertEqual(report["checks"][0]["errors"], ["missing pad", "pin one"])
        no_scale = board().replace("(scale (xyz 1 1 1))", "")
        self.assertEqual(mc.audit(no_scale, "J1", model(), mapping())["status"], "match")

    def test_command_and_sections(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            pcb, obj, spec, html = [root / name for name in ("board.kicad_pcb", "test.obj", "map.json", "out.html")]
            pcb.write_text(board(scale="1 1 2"), encoding="utf-8")
            obj.write_text(model(), encoding="utf-8")
            spec.write_text(json.dumps(mapping()), encoding="utf-8")
            args = [str(pcb), "J1", str(obj), "--sections", str(html), "--map", str(spec)]
            output, err = StringIO(), StringIO()
            with redirect_stdout(output), redirect_stderr(err):
                self.assertEqual(mc.main(args), 1)
                self.assertEqual(json.loads(output.getvalue())["status"], "mismatch")
                text = html.read_text(encoding="utf-8")
                self.assertIn("Top · X / Y", text)
                self.assertIn("Side · X / Z", text)
                self.assertEqual(text.count("<svg"), 2)
                self.assertNotIn(str(root), text)
                self.assertEqual(mc.main(args), 2)
                self.assertEqual(html.read_text(encoding="utf-8"), text)
                spec.write_text('{"units":"in","units":"mm"}', encoding="utf-8")
                self.assertEqual(mc.main(args), 2)
                self.assertIn("Duplicate field", err.getvalue())

    def test_command_without_map_and_unrelated_hole(self):
        with tempfile.TemporaryDirectory() as directory:
            pcb = Path(directory) / "board.kicad_pcb"
            section = Path(directory) / "unknown.html"
            text = board().replace("(model ", '(pad "" np_thru_hole circle (at 5 5)) (model ')
            self.assertEqual(mc.audit(text, "J1", model(), mapping())["status"], "match")
            pcb.write_text(text, encoding="utf-8")
            output = StringIO()
            with redirect_stdout(output):
                self.assertEqual(mc.main([str(pcb), "J1", "absent.obj", "--sections", str(section)]), 1)
            self.assertEqual(json.loads(output.getvalue())["status"], "unknown")
            self.assertIn("No terminal map.", section.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
