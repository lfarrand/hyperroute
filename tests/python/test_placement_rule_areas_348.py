#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 348: KiCad placement rule areas as block regions.

Verifies live agreement between HyperRoute and KiCad 10.0.9 custom DRC rules
(`!A.insideArea(...)`) across all three source types (sheet including nested
child sheets, component_class, and group), non-rectangular concave polygons,
bottom-side (`B.Cu`) areas, disabled areas, footprint-forbid keepouts,
duplicate sources, empty areas, undersized areas, explicit floorplan priority,
and byte-identical output on boards without active placement rule areas.
"""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROUTER = os.environ.get("KR_ROUTER", "")
KICAD = shutil.which("kicad-cli")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def uid(tag):
    raw = tag.encode("utf-8")
    acc = 0
    for b in raw:
        acc = (acc * 131 + b) & 0xFFFFFFFFFFFF
    return f"00000000-0000-4000-8000-{acc:012x}"


def make_footprint(ref, x, y, *, side="F", locked=False, sheet="", classes=(),
                   net1=(1, "N1"), net2=(3, "GND"), hw=1.5, hh=1.0):
    lock = "(locked yes) " if locked else ""
    extra = []
    if sheet:
        extra.append(f'(sheetname "{sheet}")')
    if classes:
        cls_tokens = " ".join(f'(class "{c}")' for c in classes)
        extra.append(f"(component_classes {cls_tokens})")
    return (
        f'(footprint "Test:SMD" {lock}(layer "{side}.Cu") (uuid "{uid("fp:" + ref)}")\n'
        f'  (at {x} {y})\n'
        f'  (property "Reference" "{ref}" (at 0 0 0) (layer "{side}.Fab"))\n'
        f'  (property "Value" "10k" (at 0 0 0) (layer "{side}.Fab"))\n'
        f'  {" ".join(extra)}\n'
        f'  (fp_rect (start {-hw} {-hh}) (end {hw} {hh}) '
        f'(stroke (width 0.05) (type solid)) (fill none) (layer "{side}.CrtYd"))\n'
        f'  (pad "1" smd rect (at -0.7 0) (size 0.6 0.6) (layers "{side}.Cu") (net {net1[0]} "{net1[1]}"))\n'
        f'  (pad "2" smd rect (at 0.7 0) (size 0.6 0.6) (layers "{side}.Cu") (net {net2[0]} "{net2[1]}"))\n'
        f')'
    )


def make_zone(name, pts, *, layers='(layers "F.Cu" "B.Cu")', forbid_footprints=False,
              placement_clause=None):
    pt_str = " ".join(f"(xy {x} {y})" for x, y in pts)
    pl_str = f"\n  (placement {placement_clause})" if placement_clause else ""
    fp_rule = "not_allowed" if forbid_footprints else "allowed"
    return (
        f'(zone (net 0) (net_name "") {layers} (uuid "{uid("zn:" + name)}") (name "{name}")\n'
        f'  (hatch edge 0.5) (connect_pads (clearance 0)) (min_thickness 0.25)\n'
        f'  (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints {fp_rule}))'
        f'{pl_str}\n'
        f'  (fill (thermal_gap 0.5) (thermal_bridge_width 0.5))\n'
        f'  (polygon (pts {pt_str}))\n'
        f')'
    )


def make_group(name, member_refs):
    members = " ".join(f'"{uid("fp:" + r)}"' for r in member_refs)
    return f'(group "{name}" (uuid "{uid("grp:" + name)}") (members {members}))'


def make_board(parts, zones, groups=(), w=80, h=60):
    body = "\n".join([*parts, *groups, *zones])
    return (
        '(kicad_pcb\n'
        '  (version 20260206)\n'
        '  (generator "test")\n'
        '  (generator_version "10.0")\n'
        '  (general (thickness 1.6))\n'
        '  (layers\n'
        '    (0 "F.Cu" signal)\n'
        '    (2 "B.Cu" signal)\n'
        '    (25 "Edge.Cuts" user)\n'
        '    (31 "F.CrtYd" user "F.Courtyard")\n'
        '    (29 "B.CrtYd" user "B.Courtyard")\n'
        '    (35 "F.Fab" user)\n'
        '    (33 "B.Fab" user)\n'
        '  )\n'
        '  (setup (pad_to_mask_clearance 0))\n'
        '  (net 0 "") (net 1 "N1") (net 2 "N2") (net 3 "GND")\n'
        f'  (gr_rect (start 0 0) (end {w} {h}) (stroke (width 0.1) (type solid)) (fill none) '
        f'(layer "Edge.Cuts") (uuid "{uid("edge")}")) \n'
        f'{body}\n'
        ')\n'
    )


def run_cmd(*args, timeout=120):
    return subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=timeout)


def kicad_outside_parts(pcb_path, dru_text, out_json):
    """Run live KiCad 10.0.9 DRC with a custom rule and return sorted outside footprint refs."""
    dru_path = Path(pcb_path).with_suffix(".kicad_dru")
    dru_path.write_text(dru_text, encoding="utf-8")
    res = run_cmd(KICAD, "pcb", "drc", "--severity-all", "--format", "json",
                  "--output", out_json, pcb_path)
    if not Path(out_json).is_file():
        raise AssertionError(f"kicad-cli failed ({res.returncode}): {res.stderr}")
    data = json.loads(Path(out_json).read_text(encoding="utf-8"))
    refs = set()
    for v in data.get("violations", []):
        if v.get("type") != "items_not_allowed":
            continue
        for item in v.get("items", []):
            m = re.match(r"Footprint\s+(\S+)", item.get("description", ""))
            if m:
                refs.add(m.group(1))
    return sorted(refs)


class PlacementRuleAreas348(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.tmp = Path(self._tmp.name)

    def _require_router(self):
        if not ROUTER or not Path(ROUTER).is_file():
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but KR_ROUTER is missing")
            self.skipTest("KR_ROUTER is not set")

    def _require_kicad(self):
        if not KICAD:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but kicad-cli is not on PATH")
            self.skipTest("kicad-cli is not available")

    def _hyperroute_outside(self, pcb_path, area_name, mode="soft"):
        fp = self.tmp / "empty_fp.json"
        fp.write_text('{"schema_version": 1}\n', encoding="utf-8")
        rep = self.tmp / f"chk_{area_name}_{mode}.json"
        res = run_cmd(ROUTER, "--pcb-in", pcb_path, "--check-floorplan", fp,
                      "--rule-areas", mode, "--report", rep)
        self.assertEqual(res.returncode, 0, f"stderr: {res.stderr}")
        data = json.loads(rep.read_text(encoding="utf-8"))
        for entry in data.get("rule_areas", {}).get("areas", []):
            if entry["name"] == area_name:
                return entry["outside_parts"]
        self.fail(f"area {area_name!r} missing from rule_areas report: {data}")

    def test_live_kicad_agreement_all_sources_nested_sheet_concave_and_bottom_side(self):
        self._require_router()
        self._require_kicad()

        # Concave L-shape: [10..50]x[10..50] minus notch [30..50]x[30..50].
        l_poly = [(10, 10), (50, 10), (50, 30), (30, 30), (30, 50), (10, 50)]
        fixtures = [
            (
                "sheet_and_nested_child",
                make_board(
                    [
                        make_footprint("R_in_parent", 20, 20, side="F", sheet="/Power/"),
                        make_footprint("R_in_child", 20, 40, side="F", sheet="/Power/Sub/Leaf/"),
                        make_footprint("R_out_notch", 40, 40, side="F", sheet="/Power/Sub/"),
                        make_footprint("R_out_side", 20, 20, side="B", sheet="/Power/"),
                        make_footprint("R_sibling", 70, 40, side="F", sheet="/Power2/"),
                    ],
                    [
                        make_zone("area_sheet", l_poly, layers='(layer "F.Cu")',
                                  placement_clause='(enabled yes) (sheetname "/Power/")'),
                    ],
                ),
                "area_sheet",
                '(version 1)\n(rule "sheet_outside"\n'
                '  (condition "A.Type == \'Footprint\' && A.memberOfSheetOrChildren(\'/Power/\') && !A.insideArea(\'area_sheet\')")\n'
                '  (constraint disallow footprint))\n',
                ["R_out_notch", "R_out_side"],
            ),
            (
                "component_class_bottom_side",
                make_board(
                    [
                        make_footprint("C_in_back", 25, 25, side="B", classes=("HV", "Analog")),
                        make_footprint("C_out_front", 25, 25, side="F", classes=("Analog",)),
                        make_footprint("C_out_xy", 65, 25, side="B", classes=("Analog",)),
                        make_footprint("C_other_cls", 65, 45, side="B", classes=("Digital",)),
                    ],
                    [
                        make_zone("area_cls", [(10, 10), (45, 10), (45, 45), (10, 45)],
                                  layers='(layer "B.Cu")',
                                  placement_clause='(enabled yes) (component_class "Analog")'),
                    ],
                ),
                "area_cls",
                '(version 1)\n(rule "cls_outside"\n'
                '  (condition "A.Type == \'Footprint\' && A.hasComponentClass(\'Analog\') && !A.insideArea(\'area_cls\')")\n'
                '  (constraint disallow footprint))\n',
                ["C_out_front", "C_out_xy"],
            ),
            (
                "group_both_sides",
                make_board(
                    [
                        make_footprint("U_in_front", 20, 20, side="F"),
                        make_footprint("U_in_back", 20, 20, side="B"),
                        make_footprint("U_out", 65, 20, side="F"),
                        make_footprint("U_nongroup", 65, 40, side="F"),
                    ],
                    [
                        make_zone("area_grp", [(10, 10), (40, 10), (40, 40), (10, 40)],
                                  layers='(layers "F.Cu" "B.Cu")',
                                  placement_clause='(enabled yes) (group "FilterGrp")'),
                    ],
                    groups=[make_group("FilterGrp", ["U_in_front", "U_in_back", "U_out"])],
                ),
                "area_grp",
                '(version 1)\n(rule "grp_outside"\n'
                '  (condition "A.Type == \'Footprint\' && A.memberOfGroup(\'FilterGrp\') && !A.insideArea(\'area_grp\')")\n'
                '  (constraint disallow footprint))\n',
                ["U_out"],
            ),
        ]

        for name, pcb_text, area_name, dru_text, expected in fixtures:
            with self.subTest(fixture=name):
                case_dir = self.tmp / name
                case_dir.mkdir()
                pcb_path = case_dir / f"{name}.kicad_pcb"
                pcb_path.write_text(pcb_text, encoding="utf-8")

                hr_out = self._hyperroute_outside(pcb_path, area_name)
                kc_out = kicad_outside_parts(pcb_path, dru_text, case_dir / "drc_before.json")
                self.assertEqual(hr_out, expected)
                self.assertEqual(hr_out, kc_out)

                # Now place all parts with --rule-areas hard and verify BOTH agree on 0 outside parts!
                placed_pcb = case_dir / f"{name}_placed.kicad_pcb"
                place_rep = case_dir / f"{name}_place.json"
                # Remove companion .kicad_dru during placement so our test DRC rule does not interfere.
                pcb_path.with_suffix(".kicad_dru").unlink()
                res = run_cmd(ROUTER, "--pcb-in", pcb_path, "--pcb-out", placed_pcb,
                              "--place", "all", "--place-only", "--place-weights", "uniform",
                              "--rule-areas", "hard", "--place-report", place_rep)
                self.assertEqual(res.returncode, 0, f"place failed: {res.stderr}")
                rep_data = json.loads(place_rep.read_text(encoding="utf-8"))
                hr_after = [e["outside_parts"] for e in rep_data["rule_areas"]["areas"] if e["name"] == area_name][0]
                kc_after = kicad_outside_parts(placed_pcb, dru_text, case_dir / "drc_after.json")
                self.assertEqual(hr_after, [])
                self.assertEqual(kc_after, [])

    def test_disabled_keepout_diagnostics_priority_and_byte_identity(self):
        self._require_router()

        # 1. Board with only a disabled placement area and a footprint-forbid keepout -> byte-identical.
        no_active = make_board(
            [
                make_footprint("R1", 20, 20, side="F", sheet="/Power/"),
                make_footprint("R2", 35, 20, side="F", sheet="/Power/"),
            ],
            [
                make_zone("disabled_area", [(5, 5), (25, 5), (25, 25), (5, 25)], layers='(layer "F.Cu")',
                          placement_clause='(enabled no) (sheetname "/Power/")'),
                make_zone("fp_forbid", [(55, 5), (70, 5), (70, 25), (55, 25)], layers='(layer "F.Cu")',
                          forbid_footprints=True),
            ],
        )
        b_path = self.tmp / "inactive.kicad_pcb"
        b_path.write_text(no_active, encoding="utf-8")
        outs = {}
        reps = {}
        for mode in ("off", "soft", "hard"):
            out_p = self.tmp / f"inactive_{mode}.kicad_pcb"
            rep_p = self.tmp / f"inactive_{mode}.json"
            r = run_cmd(ROUTER, "--pcb-in", b_path, "--pcb-out", out_p,
                        "--place", "all", "--place-only", "--rule-areas", mode, "--place-report", rep_p)
            self.assertEqual(r.returncode, 0, r.stderr)
            outs[mode] = out_p.read_bytes()
            reps[mode] = rep_p.read_bytes()
            self.assertNotIn("rule_areas", json.loads(reps[mode].decode("utf-8")))
        self.assertEqual(outs["off"], outs["soft"])
        self.assertEqual(outs["off"], outs["hard"])
        self.assertEqual(reps["off"], reps["soft"])
        self.assertEqual(reps["off"], reps["hard"])

        # 2. Duplicate source, empty area, undersized area, and explicit floorplan priority.
        diag_board = make_board(
            [
                make_footprint("R1", 15, 15, side="F", sheet="/Dup/"),
                make_footprint("R2", 50, 15, side="F", sheet="/Tiny/", hw=3.0, hh=3.0),
                make_footprint("R3", 55, 25, side="F", sheet="/Tiny/", hw=3.0, hh=3.0),
                make_footprint("R4", 40, 40, side="F", sheet="/Owned/"),
            ],
            [
                make_zone("dup1", [(5, 5), (25, 5), (25, 25), (5, 25)], layers='(layer "F.Cu")',
                          placement_clause='(enabled yes) (sheetname "/Dup/")'),
                make_zone("dup2", [(30, 5), (50, 5), (50, 25), (30, 25)], layers='(layer "F.Cu")',
                          placement_clause='(enabled yes) (sheetname "/Dup")'),
                make_zone("empty_a", [(5, 35), (25, 35), (25, 55), (5, 55)], layers='(layer "F.Cu")',
                          placement_clause='(enabled yes) (component_class "MissingClass")'),
                make_zone("tiny_a", [(45, 35), (49, 35), (49, 39), (45, 39)], layers='(layer "F.Cu")',
                          placement_clause='(enabled yes) (sheetname "/Tiny/")'),
                make_zone("owned_a", [(5, 5), (20, 5), (20, 20), (5, 20)], layers='(layer "F.Cu")',
                          placement_clause='(enabled yes) (sheetname "/Owned/")'),
            ],
        )
        d_path = self.tmp / "diag.kicad_pcb"
        d_path.write_text(diag_board, encoding="utf-8")
        fp_path = self.tmp / "override_fp.json"
        fp_path.write_text(json.dumps({
            "schema_version": 1,
            "blocks": [{
                "name": "user_owned",
                "refs": ["R4"],
                "hard_fence_um": {"x0": 60000, "y0": -55000, "x1": 75000, "y1": -40000},
            }],
        }), encoding="utf-8")
        d_out = self.tmp / "diag_out.kicad_pcb"
        d_rep = self.tmp / "diag_rep.json"
        r = run_cmd(ROUTER, "--pcb-in", d_path, "--pcb-out", d_out, "--floorplan", fp_path,
                    "--place", "all", "--place-only", "--place-weights", "uniform",
                    "--rule-areas", "soft", "--place-report", d_rep)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(d_rep.read_text(encoding="utf-8"))
        note_types = {n["type"] for n in data["rule_areas"]["notes"]}
        self.assertTrue({"duplicate_source", "no_matching_parts", "area_too_small"}.issubset(note_types))
        owned = [a for a in data["rule_areas"]["areas"] if a["name"] == "owned_a"][0]
        self.assertTrue(owned["overridden_by_floorplan"])
        self.assertEqual(owned["overridden_parts"], ["R4"])


if __name__ == "__main__":
    unittest.main()
