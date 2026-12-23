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
WARN = "(severity warning)"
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


def board(parts, extra="", size=60):
    return f'''(kicad_pcb (version 20260206) (generator "test") (generator_version "10.0") (general (thickness 1.6))
 (paper "A4") (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user) (27 "Margin" user)
 (31 "F.CrtYd" user "F.Courtyard") (29 "B.CrtYd" user "B.Courtyard") (35 "F.Fab" user) (33 "B.Fab" user))
 (setup (pad_to_mask_clearance 0)) (net 0 "")
 (gr_rect (start 0 0) (end {size} {size}) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))
 {" ".join(parts)} {extra})'''


def rule(kind, value, condition="", extra="", name="r"):
    cond = f'(condition "{condition}")' if condition else ""
    return f'(rule "{name}" {extra} (constraint {kind} (min {value})) {cond})\n'


def pair(gap, extra="", **kw):
    return [footprint("R1", 20, 20, extra, **kw), footprint("R2", 22 + gap, 20)]


CIRCLE = ('(gr_circle (center 30 25) (end 30 27) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))')
ARC = ('(gr_arc (start 28 25) (mid 30 23) (end 32 25) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))'
       '(gr_line (start 32 25) (end 28 25) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))')
HV = '(component_classes (class "HV"))'
SHEET = '(sheetname "/top/kid/") (sheetfile "a.kicad_sch")'

# name: (parts, rules, other board items)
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
}
# KiCad finds no gap error. The reader of the routing rules refuses each rule, so the verdict has an error.
REFUSED = {"overlap permitted", "class, case", "sheet"}
# KiCad gives an error. HyperRoute has no result for the second rule, so it does not pass the board.
UNKNOWN = {
    "severity": (pair(0.1), rule(PHYS, "1mm", AB, name="phys") +
                 rule(PHYS, "0.2mm", AB, "(layer outer) " + WARN, name="unknown"), ""),
    "gap": (pair(0.5), rule(CY, "1mm", name="good") +
            rule(CY, "0.2mm", "A.Orientation == 90 deg", name="unknown"), ""),
}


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
    res = run(KICAD, "pcb", "drc", "--severity-all", "--format", "json", "-o", out, pcb)
    if not Path(out).exists():
        raise AssertionError(f"kicad-cli: {res.returncode} {res.stdout} {res.stderr}")
    found = []
    for v in json.loads(Path(out).read_text(encoding="utf-8"))["violations"]:
        items = [i["description"] for i in v["items"]]
        if v["type"] == "courtyards_overlap" or (
                v["type"] == "clearance" and not any(i.startswith(("Pad", "SMD pad", "PTH pad")) for i in items)):
            found.append((v["type"], items, v["severity"]))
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
        index, (name, (parts, rules, extra)) = item
        pcb = write_board(self.tmp / str(index), board(parts, extra), rules)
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
                (-0.3, rule(CY, "1mm"), True))):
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


@unittest.skipUnless(KICAD or REQUIRE_LIVE, "kicad-cli is not available")
class DemoBoards(RouterCase):
    """The defect of the item: a 1 mm rule did not change the placement of two demo boards."""

    def check_demo(self, stem):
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
        pcb.with_suffix(".kicad_dru").write_text("(version 1)\n" + rule(CY, "1mm", name="wide"), encoding="utf-8")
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

    def test_multichannel_mixer(self):
        self.check_demo("multichannel_mixer")


if __name__ == "__main__":
    unittest.main()
