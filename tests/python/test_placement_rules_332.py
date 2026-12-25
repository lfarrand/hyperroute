#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 332: the KiCad gap rules, and the gap and grid options of the placer.

KiCad is the reference: the live tests give the same small boards to KiCad and to the audit.
"""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

ROUTER = os.environ.get("KR_ROUTER", "")
KICAD = shutil.which("kicad-cli")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"  # Then a missing KiCad is a failure.
CY, PHYS = "courtyard_clearance", "physical_clearance"
WARN, IGNORE = "(severity warning)", "(severity ignore)"
AB = "A.Reference == 'R1' && B.Reference == 'R2'"
EDGE = "A.Reference == 'R1' && B.Layer == 'Edge.Cuts'"


def footprint(ref, x, y, extra="", side="F", angle=0, locked=False):
    lock = "(locked yes)" if locked else ""
    return f'''(footprint "L:P" {lock} (layer "{side}.Cu") (uuid "{uid(ref)}") (at {x} {y} {angle}) {extra}
 (property "Reference" "{ref}" (at 0 0 0) (layer "{side}.Fab") (effects (font (size 0.5 0.5))))
 (property "Value" "v" (at 0 0 0) (layer "{side}.Fab") (effects (font (size 0.5 0.5)))) (attr smd)
 (fp_rect (start -1 -1) (end 1 1) (stroke (width 0.05) (type solid)) (fill no) (layer "{side}.CrtYd"))
 (pad "1" smd rect (at 0 0 {angle}) (size 0.5 0.5) (layers "{side}.Cu")))'''


def uid(name):
    return f"00000000-0000-4000-8000-{int.from_bytes(name.encode()[-6:], 'big'):012x}"


def board(parts, extra="", size=60, outline=None):
    outline = outline or f'(gr_rect (start 0 0) (end {size} {size}) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))'
    return f'''(kicad_pcb (version 20260206) (generator "test") (generator_version "10.0") (general (thickness 1.6))
 (paper "A4") (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user) (27 "Margin" user)
 (31 "F.CrtYd" user "F.Courtyard") (29 "B.CrtYd" user "B.Courtyard") (35 "F.Fab" user) (33 "B.Fab" user))
 (setup (pad_to_mask_clearance 0)) (net 0 "")
 {outline}
 {" ".join(parts)} {extra})'''


def rule(kind, value, condition="", extra="", name="r"):
    cond = f'(condition "{condition}")' if condition else ""
    return f'(rule "{name}" {extra} (constraint {kind} (min {value})) {cond})\n'


def no_min(text, word="max"):
    return text.replace("(min ", f"({word} ")


def pair(gap, extra="", **kw):
    return [footprint("R1", 20, 20, extra, **kw), footprint("R2", 22 + gap, 20)]


CIRCLE = ('(gr_circle (center 30 25) (end 30 27) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))')
ARC = ('(gr_arc (start 28 25) (mid 30 23) (end 32 25) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))'
       '(gr_line (start 32 25) (end 28 25) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))')
LINE = '(stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))'
# Three outlines of 60 mm with a round corner of 20 mm at (0, 0). R1 at (10, 10) is 4.37 mm from this corner.
ROUND = {
    "rectangle": f"(gr_rect (start 0 0) (end 60 60) (radius 20) (fill no) {LINE}",
    "polygon": "(gr_poly (pts (arc (start 0 20) (mid 5.857864 5.857864) (end 20 0)) (xy 60 0) (xy 60 60) (xy 0 60)) "
               f"(fill no) {LINE}",
    "curve": f"(gr_curve (pts (xy 0 20) (xy 0 8.954305) (xy 8.954305 0) (xy 20 0)) {LINE}" + "".join(
        f"(gr_line (start {a}) (end {b}) {LINE}" for a, b in (("20 0", "60 0"), ("60 0", "60 60"), ("60 60", "0 60"),
                                                             ("0 60", "0 20")))}
HV = '(component_classes (class "HV"))'
SHEET = '(sheetname "/top/kid/") (sheetfile "a.kicad_sch")'

# name: (parts, rules, other board items, the outline if it is not a square)
CASES = {
    "gap 0.991": (pair(0.991), rule(CY, "1mm"), ""),
    "gap 0.989": (pair(0.989), rule(CY, "1mm"), ""),
    "contact": (pair(0), rule(CY, "0mm"), ""),
    "overlap": (pair(-0.1), rule(CY, "0mm"), ""),
    "overlap permitted": (pair(-0.1), rule(CY, "-0.1mm"), ""),
    "turned, small": (pair(0.5, angle=45), rule(CY, "0.09mm"), ""),
    "turned, large": (pair(0.5, angle=45), rule(CY, "0.2mm"), ""),
    "later rule": (pair(0.5), rule(CY, "1mm") + rule(CY, "0.2mm", AB), ""),
    "earlier rule": (pair(0.5), rule(CY, "0.2mm", AB) + rule(CY, "1mm"), ""),
    "class": (pair(0.5, HV), rule(CY, "1mm", "A.hasComponentClass('HV')"), ""),
    "class, case": (pair(0.5, HV), rule(CY, "1mm", "A.hasComponentClass('hv')"), ""),
    "class name": (pair(0.5, HV), rule(CY, "1mm", "A.ComponentClass == 'hv'"), ""),
    "not": (pair(0.5), rule(CY, "1mm", "!(A.Reference == 'R1') && B.Reference == 'R1'"), ""),
    "courtyard layer": (pair(0.5), rule(CY, "1mm", "A.Layer == 'F.CrtYd'"), ""),
    "copper layer": (pair(0.5), rule(CY, "1mm", "A.Layer == 'F.Cu'"), ""),
    "rule on courtyard": (pair(0.5), rule(CY, "1mm", "", "(layer F.Courtyard)"), ""),
    "rule on copper": (pair(0.5), rule(CY, "1mm", "", "(layer outer)"), ""),
    "sheet": (pair(0.5, SHEET), rule(CY, "1mm", "A.memberOfSheet('/top')"), ""),
    "sheet and children": (pair(0.5, SHEET), rule(CY, "1mm", "A.memberOfSheetOrChildren('/top')"), ""),
    "library": (pair(0.5), rule(CY, "1mm", "A.Library_Link == 'L:*'"), ""),
    "field": (pair(0.5), rule(CY, "1mm", "A.getField('Value') == 'v'"), ""),
    "footprint function": (pair(0.5), rule(CY, "1mm", "A.memberOfFootprint('R1')"), ""),
    "physical 1.051": (pair(1.051), rule(PHYS, "1mm", AB), ""),
    "physical 1.049": (pair(1.049), rule(PHYS, "1mm", AB), ""),
    "physical, footprints 0.991": (pair(0.991), rule(PHYS, "1mm", AB + " && A.Type == 'Footprint' && "
                                                     "B.Type == 'Footprint'"), ""),
    "edge 3.076": ([footprint("R1", 4.076, 30)], rule(PHYS, "3mm", EDGE), ""),
    "edge 3.074": ([footprint("R1", 4.074, 30)], rule(PHYS, "3mm", EDGE), ""),
    "edge, F.Courtyard": ([footprint("R1", 2, 30)], rule(PHYS, "3mm", EDGE, "(layer F.Courtyard)"), ""),
    "edge, B.CrtYd": ([footprint("R1", 2, 30)], rule(PHYS, "3mm", EDGE, "(layer B.CrtYd)"), ""),
    "edge, back part": ([footprint("R1", 2, 30, side="B")], rule(PHYS, "3mm", EDGE, "(layer B.CrtYd)"), ""),
    "circle, near": ([footprint("R1", 30, 20)], rule(PHYS, "2.1mm", EDGE), CIRCLE),
    "circle, sufficient": ([footprint("R1", 30, 20)], rule(PHYS, "1.9mm", EDGE), CIRCLE),
    "arc, near": ([footprint("R1", 30, 20)], rule(PHYS, "2.1mm", EDGE), ARC),
    "arc, sufficient": ([footprint("R1", 30, 20)], rule(PHYS, "1.9mm", EDGE), ARC),
    # KiCad does each check separately, with the severity of its own rule.
    "warning rule with a larger gap": (pair(0.1), rule(CY, "0.25mm") + rule(PHYS, "1mm", AB, WARN), ""),
    "warning rule for the courtyards": (pair(0.5), rule(CY, "2mm", "", WARN) + rule(PHYS, "1mm", AB), ""),
    "edge, a rule for each item": ([footprint("R1", 2, 30)], rule(PHYS, "2mm", EDGE + " && A.Type == 'Footprint'") +
                                   rule(PHYS, "3mm", EDGE + " && A.Type == 'Graphic'", WARN), ""),
    "warning": (pair(0.5), rule(CY, "1mm", "", WARN), ""),
    "overlap, warning": (pair(-0.3), rule(CY, "1mm", "", WARN), ""),
    "overlap, warning with 0": (pair(-0.3), rule(CY, "0mm", "", WARN), ""),
    "overlap, rule for other parts": (pair(-0.3), rule(CY, "1mm", "A.Reference == 'R9'", WARN), ""),
    "overlap, permitted for the courtyards only": (pair(-0.3), rule(CY, "-1mm") + rule(PHYS, "1mm", AB), ""),
    # A rule applies only to its own types.
    "overlap, physical ignored": (pair(-0.3), rule(PHYS, "0.2mm", "", IGNORE), ""),
    "overlap, courtyards ignored": (pair(-0.3), rule(CY, "0.2mm", "", IGNORE), ""),
    "courtyards, then physical ignored": (pair(0.4), rule(CY, "1mm") + rule(PHYS, "0.2mm", "", IGNORE), ""),
    "physical, then courtyards ignored": (pair(0.4), rule(PHYS, "1mm", AB) + rule(CY, "0.2mm", "", IGNORE), ""),
    "edge, then courtyards ignored": ([footprint("R1", 2, 30)], rule(PHYS, "2mm", EDGE) + rule(CY, "0.2mm", "", IGNORE), ""),
    # A later rule without a minimum keeps the previous minimum and gives its own severity.
    "warning, then error with max": (pair(0.4), rule(CY, "1mm", "", WARN) + no_min(rule(CY, "5mm")), ""),
    "error, then warning with max": (pair(0.4), rule(CY, "1mm") + no_min(rule(CY, "5mm", "", WARN)), ""),
    "physical warning, then error with opt": (pair(0.4), rule(PHYS, "1mm", AB, WARN) + no_min(rule(PHYS, "5mm", AB), "opt"), ""),
    "physical error, then warning with opt": (pair(0.4), rule(PHYS, "1mm", AB) + no_min(rule(PHYS, "5mm", AB, WARN), "opt"), ""),
    "error, then ignored with max": (pair(0.4), rule(CY, "1mm") + no_min(rule(CY, "5mm", "", IGNORE)), ""),
    "overlap, warning with max": (pair(-0.3), no_min(rule(CY, "5mm", "", WARN)), ""),
    "overlap, physical warning with max": (pair(-0.3), no_min(rule(PHYS, "5mm", AB, WARN)), ""),
    "overlap, physical 0": (pair(-0.3), rule(CY, "0.2mm", "", IGNORE) + rule(PHYS, "0mm", AB), ""),
    **{f"round corner, {name}, {text}": ([footprint("R1", 10, 10)], rule(PHYS, f"{value}mm", EDGE), "", shape)
       for name, shape in ROUND.items() for text, value in (("near", 4.45), ("sufficient", 4.3))},
}
# KiCad finds no gap error. The reader of the routing rules refuses each rule, so the verdict has an error.
REFUSED = {"overlap permitted", "class, case", "sheet"}
# KiCad gives an error. HyperRoute has no result for the second rule, so it does not pass the board.
UNKNOWN = {
    "severity": (pair(0.1), rule(PHYS, "1mm", AB, name="phys") +
                 rule(PHYS, "0.2mm", AB, "(layer outer) " + WARN, name="unknown"), ""),
    "gap": (pair(0.5), rule(CY, "1mm", name="good") +
            rule(CY, "0.2mm", "A.Orientation == 90 deg", name="unknown"), ""),
    "severity without a minimum": (pair(0.4, angle=90), rule(CY, "1mm", "", WARN, name="good") +
                                   no_min(rule(CY, "5mm", "A.Orientation == 90 deg", name="unknown")), ""),
}


# Random boards with two to four rules of the two types. KR_RANDOM_BOARDS sets the number of boards.
RANDOM_SEED = 332
RANDOM_BOARDS = int(os.environ.get("KR_RANDOM_BOARDS", "24"))
RANDOM_CONDITIONS = (
    "", "", "A.Type == 'Footprint' && B.Type == 'Footprint'", "A.Type == 'Graphic'", "A.Reference == 'R1*'",
    "A.Reference == 'R*' && B.Reference == 'R*'", "!(A.Reference == 'R2*')", "A.Layer == 'B.CrtYd'",
    "B.Layer == 'Edge.Cuts'", "A.Reference == 'E*' && B.Layer == 'Edge.Cuts'", "A.Reference == 'R*' || A.Reference == 'E2'",
    "A.hasComponentClass('HV')", "A.memberOfSheet('/top/kid')", "A.getField('Value') == 'v'")
RANDOM_UNKNOWN = ("A.Orientation == 90 deg", "A.intersectsArea('x')")


def random_rule(rng, index):
    def constraint(kind):
        value = rng.choice(("0mm", "0.2mm", "0.5mm", "1mm", "1mm", "2mm", "3mm", "-0.2mm"))
        return f"(constraint {kind} " + rng.choice(
            (f"(min {value})",) * 6 + (f"(min {value}) (max 5mm)", "(max 5mm)", "(max 5mm)", "(opt 5mm)")) + ")"
    kinds = rng.choice(((CY,), (CY,), (PHYS,), (PHYS,), (CY, PHYS)))
    severity = rng.choice(("", "", "(severity error)", WARN, WARN, "(severity ignore)"))
    layer = rng.choice(("",) * 8 + ("(layer F.Courtyard)", "(layer B.CrtYd)", "(layer F.Cu)", "(layer outer)"))
    condition = rng.choice(RANDOM_UNKNOWN if rng.random() < 0.05 else RANDOM_CONDITIONS)
    return (f'(rule "r{index}" {severity} {layer} {" ".join(map(constraint, kinds))}'
            + (f' (condition "{condition}")' if condition else "") + ")\n")


def random_board(seed, locked=1.0, two_sides=0.2):
    """Return the parts and the rules: 12 pairs of parts and 6 parts near the board edge.
    `two_sides` is the share of the parts that have a courtyard on each side of the board."""
    rng = random.Random(seed)
    gaps = (-0.5, -0.3, -0.1, 0, 0.1, 0.3, 0.7, 0.9, 1.2, 1.7, 2.3, 3.5)
    both = ('(fp_rect (start -1 -1) (end 1 1) (stroke (width 0.05) (type solid)) (fill no) (layer "{}.CrtYd"))')

    def part(ref, x, y):
        side = rng.choice("FFFB")
        extra = rng.choice(("", "", HV, SHEET)) + (both.format("FB"[side == "F"]) if rng.random() < two_sides else "")
        return footprint(ref, round(x, 3), y, extra, side, rng.choice((0, 90)), rng.random() < locked)

    parts = []
    for i in range(12):
        x, y = 8 + 15 * (i % 4), 10 + 20 * (i // 4)
        parts += [part(f"R{2 * i + 1}", x, y), part(f"R{2 * i + 2}", x + 2 + rng.choice(gaps), y)]
    parts += [part(f"E{i + 1}", 79 - rng.choice([g for g in gaps if g > 0]), 8 + 12 * i) for i in range(6)]
    return parts, "".join(random_rule(rng, i) for i in range(rng.randint(2, 4)))


def run(*args, timeout=300):
    return subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=timeout)


def part_centers(path):
    text = Path(path).read_text(encoding="utf-8")
    return [(float(m[1]), float(m[2]))
            for m in re.finditer(r'\(footprint "L:P".*?\(at ([-\d.]+) ([-\d.]+)', text, re.S)]


def write_board(folder, text, rules):
    folder.mkdir(parents=True)
    (folder / "b.kicad_pcb").write_text(text, encoding="utf-8")
    (folder / "b.kicad_dru").write_text("(version 1)\n" + rules, encoding="utf-8")
    return folder / "b.kicad_pcb"


def kicad_gap_errors(pcb, out):
    """Return the KiCad violations for a gap between courtyards or to the edge. Pads do not count."""
    return [found[:3] for found in kicad_gaps(pcb, out)]


def kicad_gaps(pcb, out):
    res = run(KICAD, "pcb", "drc", "--severity-all", "--format", "json", "-o", out, pcb)
    if not Path(out).exists():
        raise AssertionError(f"kicad-cli: {res.returncode} {res.stdout} {res.stderr}")
    found = []
    for v in json.loads(Path(out).read_text(encoding="utf-8"))["violations"]:
        items = [i["description"] for i in v["items"]]
        if v["type"] == "courtyards_overlap" or (
                v["type"] == "clearance" and not any(i.startswith(("Pad", "SMD pad", "PTH pad")) for i in items)):
            found.append((v["type"], items, v["severity"], v["description"]))
    return found


@unittest.skipUnless(ROUTER and os.path.exists(ROUTER), "KR_ROUTER is not set to a router binary")
class RouterCase(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.tmp = Path(self._tmp.name)

    def place(self, pcb, *extra, name="out", mode="all"):
        out, rep = self.tmp / f"{name}.kicad_pcb", self.tmp / f"{name}.json"
        res = run(ROUTER, "--pcb-in", pcb, "--pcb-out", out, "--place", mode, "--place-only",
                  "--place-report", rep, *extra)
        report = json.loads(rep.read_text(encoding="utf-8")) if rep.exists() else None
        return res, out, report


class Options(RouterCase):
    def board(self):
        parts = [footprint(f"R{i}", 10 + 2.2 * (i % 4), 10 + 2.2 * (i // 4)) for i in range(1, 9)]
        return write_board(self.tmp / "in", board(parts, size=30), "")

    def test_defaults_give_the_same_bytes(self):
        pcb = self.board()
        bytes_of = {}
        for name, args in {"default": (), "four": ("--threads", "4"), "one": ("--threads", "1"),
                           "same": ("--place-gap-um", "250", "--place-grid-um", "250")}.items():
            res, out, report = self.place(pcb, *args, name=name)
            self.assertEqual(res.returncode, 0, res.stderr)
            bytes_of[name] = out.read_bytes()
            source = "option" if name == "same" else "default"
            spacing = report["spacing"]
            self.assertEqual((spacing["gap_um"], spacing["gap_source"]), (250, source))
            self.assertEqual((spacing["grid_um"], spacing["grid_source"]), (250, source))
        self.assertEqual(len(set(bytes_of.values())), 1)

    def test_each_value_reaches_the_placer(self):
        pcb = self.board()
        for gap, grid in ((0, 50), (100, 100), (600, 250)):
            res, out, report = self.place(pcb, "--place-gap-um", gap, "--place-grid-um", grid)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(report["spacing"]["gap_um"], gap)
            self.assertEqual(report["spacing"]["grid_um"], grid)
            boxes = part_centers(out)
            self.assertEqual(len(boxes), 8)
            for i, a in enumerate(boxes):
                for b in boxes[i + 1:]:
                    dx, dy = max(0, abs(a[0] - b[0]) - 2), max(0, abs(a[1] - b[1]) - 2)
                    self.assertGreaterEqual((dx * dx + dy * dy) ** 0.5 * 1000, gap - 0.1)

    def test_bad_values_and_missing_place_are_refused(self):
        pcb = self.board()
        for args in (("--place-gap-um", "-1"), ("--place-gap-um", "10001"), ("--place-grid-um", "0"),
                     ("--place-grid-um", "x"), ("--place-gap-um",)):
            res = run(ROUTER, "--pcb-in", pcb, "--pcb-out", self.tmp / "x.kicad_pcb", "--place", "all", *args)
            self.assertEqual(res.returncode, 64, f"{args}: {res.stderr}")
            self.assertIn(args[0], res.stderr)
        res = run(ROUTER, "--pcb-in", pcb, "--pcb-out", self.tmp / "x.kicad_pcb", "--place-gap-um", "0")
        self.assertEqual(res.returncode, 64)
        self.assertIn("--place", res.stderr)

    def test_the_rule_is_the_minimum(self):
        pcb = self.board()
        pcb.with_suffix(".kicad_dru").write_text("(version 1)\n" + rule(CY, "1mm", name="wide"), encoding="utf-8")
        for gap in (0, 250, 1500):
            res, out, report = self.place(pcb, "--place-gap-um", gap, "--place-grid-um", "50")
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(report["spacing"]["board_rules"][0]["name"], "wide")
            self.assertEqual(report["spacing"]["board_rule_findings"], [])
            if KICAD:
                shutil.copy(pcb.with_suffix(".kicad_dru"), out.with_suffix(".kicad_dru"))
                self.assertEqual(kicad_gap_errors(out, self.tmp / "drc.json"), [])

    def test_locked_parts_stay_and_get_a_message(self):
        parts = [footprint("R1", 10, 10, locked=True), footprint("R2", 12.5, 10, locked=True), footprint("R3", 20, 20)]
        pcb = write_board(self.tmp / "in", board(parts, size=30), rule(CY, "1mm", name="wide"))
        res, out, report = self.place(pcb)
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("rule 'wide'", res.stderr)
        self.assertIn("'R1' and 'R2'", res.stderr)
        self.assertEqual(len(report["spacing"]["board_rule_findings"]), 1)
        self.assertIn("(at 10 10", out.read_text(encoding="utf-8"))
        self.assertIn("(at 12.5 10", out.read_text(encoding="utf-8"))


@unittest.skipUnless(KICAD or REQUIRE_LIVE, "kicad-cli is not available")
class KiCadComparison(RouterCase):
    def one(self, item):
        index, (name, (parts, rules, extra, *outline)) = item
        pcb = write_board(self.tmp / str(index), board(parts, extra, 60, *outline), rules)
        kicad = kicad_gap_errors(pcb, pcb.with_name("drc.json"))
        rep = pcb.with_name("audit.json")
        res = run(ROUTER, "--pcb-in", pcb, "--audit-board", "--audit-json", rep)
        self.assertTrue(rep.exists(), res.stderr)
        report = json.loads(rep.read_text(encoding="utf-8"))
        return name, kicad, report["placement_rules"], report["verdict"], res.returncode

    def all(self, cases):
        with ThreadPoolExecutor(6) as pool:
            return list(pool.map(self.one, enumerate(cases.items())))

    def test_the_audit_gives_the_result_of_kicad(self):
        results = self.all(CASES)
        self.assertGreater(sum(bool(k) for _, k, *_ in results), 10)
        self.assertGreater(sum(not k for _, k, *_ in results), 10)
        for name, kicad, audit, verdict, code in results:
            with self.subTest(name):
                severities = {severity for *_, severity in kicad}
                self.assertEqual(severities, {f["severity"] for f in audit["findings"]}, f"KiCad {kicad}, audit {audit}")
                self.assertEqual("error" in severities, audit["failed"] > 0)
                if name not in REFUSED:
                    self.assertEqual("error" in severities, verdict["verdict"] == "drc-failed" and code == 3, verdict)
                self.assertEqual(audit["not_evaluated"], 0)

    def test_a_rule_without_a_result_does_not_pass(self):
        for name, kicad, audit, verdict, code in self.all(UNKNOWN):
            with self.subTest(name):
                self.assertEqual({severity for *_, severity in kicad}, {"error"})
                self.assertEqual([(f["code"], f["rule"]) for f in audit["findings"]], [("rule_not_evaluated", "unknown")])
                self.assertIn("placement_rules", verdict["checks_not_run"])
                self.assertNotEqual(code, 0)

    def test_two_locked_parts_have_the_severity_of_kicad(self):
        for index, (gap, rules, fails) in enumerate((
                (0.5, rule(CY, "1mm") + rule(PHYS, "2mm", AB, WARN), True),
                (0.5, rule(CY, "1mm", "", WARN), False),
                (-0.3, rule(CY, "1mm", "", WARN), False),
                (-0.3, rule(CY, "1mm"), True),
                (-0.3, rule(CY, "0mm", name="r") + rule(PHYS, "0.2mm", "", IGNORE, name="off"), True),
                (0.4, rule(CY, "1mm", "", WARN, name="first") + no_min(rule(CY, "5mm")), True))):
            with self.subTest(rules):
                parts = [footprint("R1", 20, 20, locked=True), footprint("R2", 22 + gap, 20, locked=True)]
                pcb = write_board(self.tmp / f"locked{index}", board(parts), rules)
                res, out, report = self.place(pcb, name=f"locked{index}-out")
                shutil.copy(pcb.with_suffix(".kicad_dru"), out.with_suffix(".kicad_dru"))
                kicad = kicad_gap_errors(out, self.tmp / f"locked{index}.json")
                self.assertEqual("error" in {severity for *_, severity in kicad}, fails)
                self.assertEqual(res.returncode, 3 if fails else 0, res.stderr)
                self.assertIn("rule 'r'", res.stderr)
                self.assertGreater(len(report["spacing"]["board_rule_findings"]), 0)

    def test_a_full_board_with_round_corners(self):
        parts = [footprint(f"R{i}", 5 + 2.1 * (i % 6), 5 + 2.1 * (i // 6)) for i in range(1, 31)]
        outline = f"(gr_rect (start 0 0) (end 20 20) (radius 8) (fill no) {LINE}"
        pcb = write_board(self.tmp / "round", board(parts, outline=outline), rule(PHYS, "1mm", "B.Layer == 'Edge.Cuts'"))
        res, out, _ = self.place(pcb)
        self.assertEqual(res.returncode, 0, res.stderr)
        shutil.copy(pcb.with_suffix(".kicad_dru"), out.with_suffix(".kicad_dru"))
        self.assertEqual(kicad_gap_errors(out, self.tmp / "round.json"), [])

    def test_decoupling_capacitors_obey_the_rule(self):
        """Item 328 and a gap rule in one job, on the USB-C board. The capacitors C1 to C8 move."""
        import decoupling_placement_eval as dpe
        text, _ = dpe.withhold_capacitors(dpe.DEFAULT_BOARD.read_text(encoding="utf-8"))
        for value, grid in ((0.8, 250), (0.8, 25), (4, 250), (4, 25)):
            with self.subTest(value=value, grid=grid):
                name = f"usb-{value}-{grid}"
                pcb = write_board(self.tmp / name, text, rule(CY, f"{value}mm", "A.Reference == 'C*' && B.Reference == 'U*'"))
                res, out, report = self.place(pcb, "--place-decoupling", "on", "--place-grid-um", grid, name=f"{name}-out",
                                              mode="missing")
                self.assertEqual(res.returncode, 0, res.stderr)
                self.assertEqual(report["spacing"]["board_rule_findings"], [])
                shutil.copy(pcb.with_suffix(".kicad_dru"), out.with_suffix(".kicad_dru"))
                self.assertEqual([f for f in kicad_gaps(out, self.tmp / f"{name}.json")
                                  if f[0] == "courtyards_overlap" and "rule 'r'" in f[3]], [])
                rows = report["decoupling"]["capacitors"]
                self.assertEqual(sorted(r["ref"] for r in rows), ["C1", "C2", "C3", "C4", "C7", "C8"])
                self.assertEqual(next(r["net"] for r in rows if r["ref"] == "C1"), "VBIAS")
                for row in rows:
                    self.assertEqual(row["met"], row["distance_mm"] <= row["limit_mm"])
                    self.assertEqual(row["met"], not row["reason"])
                if value == 4:
                    self.assertIn("a gap rule of the board keeps the capacitor outside the limit", {r["reason"] for r in rows})

    @staticmethod
    def by_parts(found):
        """KiCad: the severity and the rule for each pair of parts, or for one part and the edge."""
        result = {}
        for _, items, severity, text in found:
            refs = {m for i in items for m in re.findall(r"\b[RE]\d+\b", i)}
            edge = any("Edge.Cuts" in i for i in items)
            if any(" field of " in i for i in items):
                continue  # HyperRoute checks only the courtyards.
            if len(refs) == (1 if edge else 2):  # Not the drawing lines of one part.
                name = re.search(r"rule '?(r\d)\b", text)
                result.setdefault(frozenset(refs), set()).add((severity, name[1] if name else "overlap"))
        return result

    @staticmethod
    def kicad_reach(rules):
        """KiCad searches only to the largest physical_clearance without a condition, if there is one (mm)."""
        return max([float(m[1]) for line in rules.splitlines() if "(condition" not in line
                    for m in re.finditer(PHYS + r" \(min ([-\d.]+)mm", line)], default=0) or float("inf")

    def random_one(self, seed):
        """Return the differences between KiCad and HyperRoute for one random board."""
        parts, rules = random_board(seed)
        folder = self.tmp / f"random{seed}"
        pcb = write_board(folder, board(parts, size=80), rules)
        found = kicad_gaps(pcb, folder / "drc.json")
        kicad = self.by_parts(found)
        run(ROUTER, "--pcb-in", pcb, "--audit-board", "--audit-json", folder / "audit.json")
        audit = json.loads((folder / "audit.json").read_text(encoding="utf-8"))["placement_rules"]
        res = run(ROUTER, "--pcb-in", pcb, "--place", "all", "--place-only")  # All parts are locked.
        ours, unknown, overlaps, far = {}, set(), set(), {}
        for f in audit["findings"]:
            if f["code"] == "rule_not_evaluated":
                unknown.add(f["rule"])
            else:
                ours.setdefault(frozenset({f["part"], f["other_part"]} - {""}), set()).add((f["severity"], f["rule"]))
                overlaps |= {frozenset({f["part"], f["other_part"]})} if f["code"] == "courtyard_overlap" else set()
                gap = re.search(r" is ([\d.]+) mm, the rule needs", f["detail"])
                if gap and float(gap[1]) > self.kicad_reach(rules) - 0.1 and PHYS in rules.splitlines()[int(f["rule"][1:])]:
                    far.setdefault(frozenset({f["part"], f["other_part"]} - {""}), set()).add((f["severity"], f["rule"]))
        out, missed = [], set()
        for key in sorted(kicad.keys() | ours.keys(), key=sorted):
            k, h = kicad.get(key, set()), ours.get(key, set())
            if k != h and far.get(key):  # KiCad does not find these gaps.
                missed |= far[key] - k
                h = h - (far[key] - k)
            if unknown:  # Only the results that do not depend on the unknown rule are certain.
                k, h = {s for s, _ in k}, {s for s, _ in h}
                if h <= k:
                    continue
            elif any(c in rules for c in RANDOM_UNKNOWN):  # HyperRoute can name a different rule with the same severity.
                k, h = {s for s, _ in k}, {s for s, _ in h}
            elif key in overlaps:  # KiCad does not name the rule of an overlap of two courtyards.
                named = {x for x in k if x[1] != "overlap"}
                if named <= h and {s for s, _ in k} == {s for s, _ in h}:
                    continue
            if k != h:
                out.append(f"{sorted(key)}: KiCad {sorted(k)}, HyperRoute {sorted(h)}")
        errors = any(s == "error" for v in kicad.values() for s, _ in v)
        if res.returncode != (3 if errors or unknown or "error" in {s for s, _ in missed} else 0):
            out.append(f"--place-only: exit code {res.returncode}, KiCad error {errors}, no result {sorted(unknown)}")
        counts = (len(kicad), errors, bool(unknown), len(found), bool(missed))
        return seed, counts, [f"seed {seed}: {d}\n{rules}" for d in out]

    def random_placement(self, seed):
        """Place a random board. If HyperRoute passes the result, KiCad must have no error."""
        # The placer does not keep a gap on the side opposite to a footprint. It reports such an overlap.
        parts, rules = random_board(seed, 0.2, 0)
        pcb = write_board(self.tmp / f"place{seed}", board(parts, size=80), rules)
        res, out, _ = self.place(pcb, name=f"place{seed}-out")
        shutil.copy(pcb.with_suffix(".kicad_dru"), out.with_suffix(".kicad_dru"))
        kicad = self.by_parts(kicad_gaps(out, self.tmp / f"place{seed}-drc.json"))
        errors = {k: v for k, v in kicad.items() if any(s == "error" for s, _ in v)}
        return seed, res.returncode, errors, rules

    def test_random_placements_have_no_hidden_error(self):
        with ThreadPoolExecutor(6) as pool:
            results = list(pool.map(self.random_placement, range(RANDOM_SEED, RANDOM_SEED + RANDOM_BOARDS // 2)))
        passed = [r for r in results if r[1] == 0]
        if RANDOM_BOARDS > 24:
            print(f"{len(results)} placements, {len(passed)} with exit code 0, "
                  f"{sum(bool(r[2]) for r in results)} with a KiCad error")
        self.assertGreater(len(passed), len(results) // 4)
        self.assertEqual([r for r in passed if r[2]], [])

    def test_random_boards_give_the_result_of_kicad(self):
        with ThreadPoolExecutor(6) as pool:
            results = list(pool.map(self.random_one, range(RANDOM_SEED, RANDOM_SEED + RANDOM_BOARDS)))
        self.assertGreater(sum(c[0] > 0 for _, c, _ in results), RANDOM_BOARDS // 2)
        if RANDOM_BOARDS > 24:
            print(f"{len(results)} boards, {sum(c[0] for _, c, _ in results)} pairs with a finding, "
                  f"{sum(c[1] for _, c, _ in results)} boards with an error, {sum(c[2] for _, c, _ in results)} with "
                  f"an unknown rule, {sum(c[4] for _, c, _ in results)} with a gap that KiCad does not find")
        self.assertEqual([d for *_, out in results for d in out], [])


@unittest.skipUnless(KICAD or REQUIRE_LIVE, "kicad-cli is not available")
class DemoBoards(RouterCase):
    """The defect of the item: a 1 mm rule did not change the placement of two demo boards."""

    def check_demo(self, stem, more_rules=""):
        import bench
        path = next((q for p in bench.demo_boards() if (q := Path(p).with_name(f"{stem}.kicad_pcb")).exists()), None)
        if path is None:
            self.assertFalse(REQUIRE_LIVE, f"the KiCad demo {stem} is not available")
            self.skipTest(f"the KiCad demo {stem} is not available")
        folder = self.tmp / stem
        folder.mkdir()
        pcb = folder / f"{stem}.kicad_pcb"
        shutil.copy(path, pcb)
        project = Path(path).with_suffix(".kicad_pro")
        if project.exists():
            shutil.copy(project, pcb.with_suffix(".kicad_pro"))
        pcb.with_suffix(".kicad_dru").write_text("(version 1)\n" + rule(CY, "1mm", name="wide") + more_rules, encoding="utf-8")
        res, out, report = self.place(pcb, "--threads", "4", name=f"{stem}-out")
        for suffix in (".kicad_dru", ".kicad_pro"):
            if pcb.with_suffix(suffix).exists():
                shutil.copy(pcb.with_suffix(suffix), out.with_suffix(suffix))
        named = " ".join(report["spacing"]["board_rule_findings"]) + res.stderr
        for kind, items, _ in kicad_gap_errors(out, self.tmp / f"{stem}-drc.json"):
            if kind == "courtyards_overlap":
                refs = [i.replace("Footprint ", "") for i in items]
                self.assertTrue(all(f"'{r}'" in named for r in refs), f"KiCad reports {refs}; the report does not")

    def test_pic_programmer(self):
        self.check_demo("pic_programmer")

    def test_a_rule_that_ignores_the_other_type(self):
        self.check_demo("pic_programmer", rule(PHYS, "0.2mm", "", IGNORE, name="off"))

    def test_multichannel_mixer(self):
        self.check_demo("multichannel_mixer")


if __name__ == "__main__":
    unittest.main()
