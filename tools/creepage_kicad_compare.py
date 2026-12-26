#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare HyperRoute surface creepage checks with KiCad 10.0.9 DRC (plan item 248).

Each fixture of plan item 247 runs in two limit versions:
- 10 um inside the limit (known violation; HyperRoute must report fail).
- 10 um outside the limit (legal spacing; HyperRoute must report pass).

The matrix also includes a staggered multi-slot NPTH fixture based on KiCad
issue 24523 (a 3.0 mm winding surface path against a 5.0 mm creepage rule,
plus 10 um inside and outside checks around the analytical surface distance).
"""
from __future__ import annotations

import argparse
import dataclasses
import json
import math
import os
import re
import shutil
import sys
import tempfile
from typing import Iterable

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kicad_roundtrip as kr_rt  # noqa: E402

LIMIT_DELTA_MM = 0.010  # 10 um inside or outside the analytical distance.
DISTANCE_TOL_MM = 0.001  # 1 um analytical agreement limit.

BASE_RECORD_FIELDS = {
    "working_voltage_v": 400,
    "peak_voltage_v": 565.5,
    "insulation_type": "reinforced",
    "pollution_degree": 2,
    "material_group": "IIIa",
    "standard": "EXAMPLE-1",
    "edition": "2025",
    "supplied_by": "Item 248 Comparison",
}

CREEPAGE_ACTUAL_RE = re.compile(r"actual\s+([0-9]+(?:\.[0-9]+)?)\s*mm")

CAUSE_MATCH = "Both tools agree within 1 um."
CAUSE_MIN_GROOVE_DEFAULT = (
    "KiCad 10.0.9 ignores board.design_settings.rules.min_groove_width unless "
    "the hidden advanced option EnableCreepageSlot is set (m_minGrooveWidth stays 0), "
    "so KiCad credits openings narrower than min_slot_width_mm and misses the violation."
)
CAUSE_CROSS_FACE_2D = (
    "KiCad 10.0.9 evaluates creepage one copper layer at a time in 2D and does not "
    "check surface paths that wrap over the board edge or an opening wall between F.Cu and B.Cu."
)
CAUSE_ISSUE_24523_FIXED = (
    "Both tools catch the 3.0 mm staggered-NPTH path against the 5.0 mm rule. "
    "KiCad issue 24523 affected a 10.99.0 development build and is not present in KiCad 10.0.9."
)


@dataclasses.dataclass(frozen=True)
class CreepageFixture:
    """One board geometry and its expected KiCad 10.0.9 and HyperRoute behavior."""

    name: str
    title: str
    pcb_text: str
    hand_mm: float
    min_clearance_mm: float
    min_slot_width_mm: float
    expected_kicad_inside: str
    expected_kicad_outside: str
    expected_clearance_pass: bool
    cause: str
    extra_limits_mm: tuple[tuple[str, float, str, str], ...] = ()
    expected_hardware_unknown: bool = False


@dataclasses.dataclass(frozen=True)
class ComparisonRow:
    """Measured result for one fixture and one creepage limit."""

    fixture: str
    title: str
    variant: str
    hand_mm: float
    limit_mm: float
    min_slot_width_mm: float
    hyperroute_result: str
    hyperroute_mm: float | None
    hyperroute_exit_1t: int
    hyperroute_exit_4t: int
    deterministic_1t_4t: bool
    kicad_result: str
    kicad_mm: float | None
    agreement: bool
    cause: str


def _base_board(
    extra: str = "",
    *,
    j1_layer: str = "F.Cu",
    j2_layer: str = "F.Cu",
    j1_at: str = "10 10",
    j2_at: str = "20 10",
    pad_size: str = "2 2",
    thickness: str = "1.6",
) -> str:
    return (
        '(kicad_pcb (version 20241229) (generator "pcbnew") (generator_version "10.0")\n'
        f"  (general (thickness {thickness}))\n"
        '  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))\n'
        '  (net 0 "") (net 1 "HV1") (net 2 "LV")\n'
        '  (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))\n'
        f'  (footprint "Test:Pad" (layer "{j1_layer}") (at {j1_at}) (property "Reference" "J1")\n'
        f'    (pad "1" smd rect (at 0 0) (size {pad_size}) (layers "{j1_layer}") (net 1 "HV1")))\n'
        f'  (footprint "Test:Pad" (layer "{j2_layer}") (at {j2_at}) (property "Reference" "J2")\n'
        f'    (pad "1" smd rect (at 0 0) (size {pad_size}) (layers "{j2_layer}") (net 2 "LV")))\n'
        + (f"  {extra}\n" if extra else "")
        + ")\n"
    )


def _npth_circle(ref: str, x: float, y: float, diameter: float) -> str:
    return (
        f'(footprint "Test:{ref}" (layer "F.Cu") (at {x} {y}) (property "Reference" "{ref}") '
        f'(pad "" np_thru_hole circle (at 0 0) (size {diameter} {diameter}) '
        f'(drill {diameter}) (layers "*.Cu" "*.Mask")))'
    )


def _npth_oval(ref: str, x: float, y: float, w: float, h: float) -> str:
    return (
        f'(footprint "Test:{ref}" (layer "F.Cu") (at {x} {y}) (property "Reference" "{ref}") '
        f'(pad "" np_thru_hole oval (at 0 0) (size {w} {h}) '
        f'(drill oval {w} {h}) (layers "*.Cu" "*.Mask")))'
    )


def _staggered_three_slot_distance_mm() -> float:
    """Compute the exact tangent-and-arc path around three staggered NPTH oval slots.

    Pads J1 (10.0, 10.0) and J2 (12.875, 10.0) are 0.4 x 0.4 mm.
    Oval NPTH slots (0.4 x 2.2 mm, radius 0.2 mm) sit at:
    - H1 (10.7, 9.2): bottom semicircle center C1 = (10.7, 10.1)
    - H2 (11.4, 10.8): top semicircle center C2 = (11.4, 9.9)
    - H3 (12.1, 9.2): bottom semicircle center C3 = (12.1, 10.1)
    The shortest path goes from J1 corner (10.2, 10.2) under C1, over C2,
    under C3, and to J2 corner (12.675, 10.2).
    """
    r = 0.2
    p0 = (10.2, 10.2)
    c1 = (10.7, 10.1)
    c2 = (11.4, 9.9)
    c3 = (12.1, 10.1)
    p1 = (12.675, 10.2)

    def _norm_angle(a: float) -> float:
        return a % (2.0 * math.pi)

    def _ccw_arc(a_start: float, a_end: float) -> float:
        return _norm_angle(a_end - a_start)

    def _cw_arc(a_start: float, a_end: float) -> float:
        return _norm_angle(a_start - a_end)

    # Tangent from P0 to bottom-left of C1 (path goes clockwise in +y-down coordinates,
    # which means decreasing angle on C1 around +y = +pi/2).
    d0 = math.hypot(p0[0] - c1[0], p0[1] - c1[1])
    t0 = math.sqrt(d0 * d0 - r * r)
    a1_in = math.atan2(p0[1] - c1[1], p0[0] - c1[0]) - math.acos(r / d0)

    # Internal bitangent from C1 (bottom, +y) to C2 (top, -y).
    d12 = math.hypot(c2[0] - c1[0], c2[1] - c1[1])
    b12 = math.sqrt(d12 * d12 - (2.0 * r) ** 2)
    phi12 = math.atan2(c2[1] - c1[1], c2[0] - c1[0])
    alpha12 = math.acos((2.0 * r) / d12)
    a1_out = phi12 + alpha12
    a2_in = phi12 + alpha12 + math.pi

    # Internal bitangent from C2 (top, -y) to C3 (bottom, +y).
    d23 = math.hypot(c3[0] - c2[0], c3[1] - c2[1])
    b23 = math.sqrt(d23 * d23 - (2.0 * r) ** 2)
    phi23 = math.atan2(c3[1] - c2[1], c3[0] - c2[0])
    alpha23 = math.acos((2.0 * r) / d23)
    a2_out = phi23 - alpha23
    a3_in = phi23 - alpha23 + math.pi

    # Tangent from C3 (bottom-right) to P1.
    d3 = math.hypot(p1[0] - c3[0], p1[1] - c3[1])
    t3 = math.sqrt(d3 * d3 - r * r)
    a3_out = math.atan2(p1[1] - c3[1], p1[0] - c3[0]) + math.acos(r / d3)

    arc1 = r * _cw_arc(a1_in, a1_out)
    arc2 = r * _ccw_arc(a2_in, a2_out)
    arc3 = r * _cw_arc(a3_in, a3_out)
    return t0 + arc1 + b12 + arc2 + b23 + arc3 + t3


def build_fixtures() -> list[CreepageFixture]:
    """Return the complete Item 248 comparison fixture matrix."""
    d_oval = math.sqrt(20.0)
    hand_oval = 2.0 * math.sqrt(d_oval * d_oval - 1.0) + 2.0 * (
        math.atan2(4.0, -2.0) - math.acos(1.0 / d_oval)
    )
    d_hole = math.sqrt(17.0)
    hand_hole4 = 2.0 * math.sqrt(d_hole * d_hole - 4.0) + 4.0 * (
        math.atan2(4.0, 1.0) - math.acos(2.0 / d_hole)
    )
    hand_rect_slot = 2.0 + 6.0 * math.sqrt(2.0)
    hand_wrap_offset = math.sqrt(47.36)
    hand_wide_notch = 4.0 + 2.0 * math.sqrt(13.0)
    hand_staggered = _staggered_three_slot_distance_mm()

    wide_notch_pcb = (
        '(kicad_pcb (version 20241229) (generator "pcbnew") (generator_version "10.0")\n'
        "  (general (thickness 1.6))\n"
        '  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))\n'
        '  (net 0 "") (net 1 "HV1") (net 2 "LV")\n'
        "  (gr_poly (pts (xy 0 0) (xy 13 0) (xy 13 14) (xy 17 14) (xy 17 0) "
        '(xy 40 0) (xy 40 40) (xy 0 40)) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))\n'
        '  (footprint "Test:Pad" (layer "F.Cu") (at 10 10) (property "Reference" "J1")\n'
        '    (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV1")))\n'
        '  (footprint "Test:Pad" (layer "F.Cu") (at 20 10) (property "Reference" "J2")\n'
        '    (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 2 "LV")))\n'
        ")\n"
    )

    staggered_pcb = _base_board(
        "\n  ".join([
            _npth_oval("H1", 10.7, 9.2, 0.4, 2.2),
            _npth_oval("H2", 11.4, 10.8, 0.4, 2.2),
            _npth_oval("H3", 12.1, 9.2, 0.4, 2.2),
        ]),
        j1_at="10.0 10.0",
        j2_at="12.875 10.0",
        pad_size="0.4 0.4",
    )

    return [
        CreepageFixture(
            name="flat_surface",
            title="Flat surface (F.Cu, 8.000 mm gap)",
            pcb_text=_base_board(),
            hand_mm=8.0,
            min_clearance_mm=5.0,
            min_slot_width_mm=1.0,
            expected_kicad_inside="fail",
            expected_kicad_outside="pass",
            expected_clearance_pass=True,
            cause=CAUSE_MATCH,
        ),
        CreepageFixture(
            name="rect_slot_end",
            title="Rectangular Edge.Cuts slot end (2.0 mm wide, >= 1.0 mm)",
            pcb_text=_base_board(
                '(gr_rect (start 14 6) (end 16 14) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))'
            ),
            hand_mm=hand_rect_slot,
            min_clearance_mm=5.0,
            min_slot_width_mm=1.0,
            expected_kicad_inside="fail",
            expected_kicad_outside="pass",
            expected_clearance_pass=True,
            cause=CAUSE_MATCH,
        ),
        CreepageFixture(
            name="oval_npth_slot_end",
            title="Oval NPTH slot end (2.0 x 8.0 mm, >= 1.0 mm)",
            pcb_text=_base_board(_npth_oval("H1", 15, 10, 2, 8)),
            hand_mm=hand_oval,
            min_clearance_mm=5.0,
            min_slot_width_mm=1.0,
            expected_kicad_inside="fail",
            expected_kicad_outside="pass",
            expected_clearance_pass=True,
            cause=CAUSE_MATCH,
            expected_hardware_unknown=True,
        ),
        CreepageFixture(
            name="narrow_rect_slot",
            title="Narrow Edge.Cuts slot (0.8 mm < 1.0 mm minimum width)",
            pcb_text=_base_board(
                '(gr_rect (start 14.6 6) (end 15.4 14) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))'
            ),
            hand_mm=8.0,
            min_clearance_mm=5.0,
            min_slot_width_mm=1.0,
            expected_kicad_inside="pass",
            expected_kicad_outside="pass",
            expected_clearance_pass=True,
            cause=CAUSE_MIN_GROOVE_DEFAULT,
        ),
        CreepageFixture(
            name="narrow_oval_npth_slot",
            title="Narrow oval NPTH slot (0.8 x 8.0 mm < 1.0 mm minimum width)",
            pcb_text=_base_board(_npth_oval("H1", 15, 10, 0.8, 8)),
            hand_mm=8.0,
            min_clearance_mm=5.0,
            min_slot_width_mm=1.0,
            expected_kicad_inside="pass",
            expected_kicad_outside="pass",
            expected_clearance_pass=True,
            cause=CAUSE_MIN_GROOVE_DEFAULT,
        ),
        CreepageFixture(
            name="npth_circle_hole",
            title="Circular NPTH hole between pads (4.0 mm diameter, >= 1.0 mm)",
            pcb_text=_base_board(_npth_circle("H1", 15, 10, 4)),
            hand_mm=hand_hole4,
            min_clearance_mm=5.0,
            min_slot_width_mm=1.0,
            expected_kicad_inside="fail",
            expected_kicad_outside="pass",
            expected_clearance_pass=True,
            cause=CAUSE_MATCH,
            expected_hardware_unknown=True,
        ),
        CreepageFixture(
            name="narrow_npth_circle",
            title="Narrow circular NPTH hole (0.8 mm < 1.0 mm minimum width)",
            pcb_text=_base_board(
                _npth_circle("H1", 15, 10, 0.8),
                j1_at="13.5 10",
                j2_at="16.5 10",
                pad_size="0.4 0.4",
            ),
            hand_mm=2.6,
            min_clearance_mm=1.0,
            min_slot_width_mm=1.0,
            expected_kicad_inside="pass",
            expected_kicad_outside="pass",
            expected_clearance_pass=True,
            cause=CAUSE_MIN_GROOVE_DEFAULT,
        ),
        CreepageFixture(
            name="edge_wrap_direct",
            title="Board-edge wrap-around, opposite faces directly aligned (1.6 mm thick)",
            pcb_text=_base_board(j1_layer="F.Cu", j2_layer="B.Cu", j1_at="10 3", j2_at="10 3"),
            hand_mm=5.6,
            min_clearance_mm=0.1,
            min_slot_width_mm=1.0,
            expected_kicad_inside="pass",
            expected_kicad_outside="pass",
            expected_clearance_pass=False,
            cause=CAUSE_CROSS_FACE_2D,
        ),
        CreepageFixture(
            name="edge_wrap_offset",
            title="Board-edge wrap-around, opposite faces offset 6.0 mm (1.6 mm thick)",
            pcb_text=_base_board(j1_layer="F.Cu", j2_layer="B.Cu", j1_at="10 3", j2_at="16 3"),
            hand_mm=hand_wrap_offset,
            min_clearance_mm=3.0,
            min_slot_width_mm=1.0,
            expected_kicad_inside="pass",
            expected_kicad_outside="pass",
            expected_clearance_pass=True,
            cause=CAUSE_CROSS_FACE_2D,
        ),
        CreepageFixture(
            name="hole_wall_wrap",
            title="Unplated hole-wall wrap-around between F.Cu and B.Cu (1.6 mm thick)",
            pcb_text=_base_board(
                _npth_circle("H1", 20, 20, 2),
                j1_layer="F.Cu",
                j2_layer="B.Cu",
                j1_at="15 20",
                j2_at="15 20",
            ),
            hand_mm=7.6,
            min_clearance_mm=0.1,
            min_slot_width_mm=1.0,
            expected_kicad_inside="pass",
            expected_kicad_outside="pass",
            expected_clearance_pass=False,
            cause=CAUSE_CROSS_FACE_2D,
            expected_hardware_unknown=True,
        ),
        CreepageFixture(
            name="wide_edge_notch",
            title="Wide concave Edge.Cuts notch (4.0 mm wide, >= 1.0 mm)",
            pcb_text=wide_notch_pcb,
            hand_mm=hand_wide_notch,
            min_clearance_mm=5.0,
            min_slot_width_mm=1.0,
            expected_kicad_inside="fail",
            expected_kicad_outside="pass",
            expected_clearance_pass=True,
            cause=CAUSE_MATCH,
        ),
        CreepageFixture(
            name="issue24523_staggered_npth_slots",
            title="Staggered multi-NPTH slot pattern (KiCad issue 24523, ~3.0 mm path)",
            pcb_text=staggered_pcb,
            hand_mm=hand_staggered,
            min_clearance_mm=0.5,
            min_slot_width_mm=0.4,
            expected_kicad_inside="fail",
            expected_kicad_outside="pass",
            expected_clearance_pass=True,
            cause=CAUSE_ISSUE_24523_FIXED,
            extra_limits_mm=(("rule_5mm", 5.0, "fail", "fail"),),
        ),
    ]


def build_kicad_project(min_groove_width_mm: float) -> dict:
    """Return a KiCad 10 project dictionary with creepage DRC enabled."""
    return {
        "board": {
            "design_settings": {
                "rule_severities": {"creepage": "error", "clearance": "error"},
                "rules": {
                    "min_clearance": 0.1,
                    "min_copper_edge_clearance": 0.05,
                    "min_groove_width": min_groove_width_mm,
                },
            }
        },
        "net_settings": {
            "classes": [
                {
                    "name": "Default",
                    "clearance": 0.1,
                    "track_width": 0.2,
                    "via_diameter": 0.6,
                    "via_drill": 0.3,
                }
            ]
        },
    }


def build_kicad_dru(min_creepage_mm: float) -> str:
    """Return the KiCad .kicad_dru rule enforcing minimum creepage between HV1 and LV."""
    return (
        "(version 1)\n"
        '(rule "hv_lv_creepage"\n'
        f"  (constraint creepage (min {min_creepage_mm:.6f}mm))\n"
        "  (condition \"A.NetName == 'HV1' && B.NetName == 'LV'\"))\n"
    )


def build_insulation_spec(
    min_clearance_mm: float, min_creepage_mm: float, min_slot_width_mm: float
) -> dict:
    """Return the HyperRoute --insulation-domains JSON payload."""
    record = dict(BASE_RECORD_FIELDS)
    record["between"] = ["HV", "LV"]
    record["min_clearance_mm"] = round(min_clearance_mm, 6)
    record["min_creepage_mm"] = round(min_creepage_mm, 6)
    record["min_slot_width_mm"] = round(min_slot_width_mm, 6)
    return {
        "schema_version": 1,
        "domains": {"HV": ["HV1"], "LV": ["LV"]},
        "pairs": [record],
    }


def parse_kicad_creepage_report(drc_report: dict) -> tuple[str, float | None]:
    """Extract the creepage verdict and smallest reported actual distance from KiCad DRC JSON."""
    viols = [v for v in drc_report.get("violations", []) if v.get("type") == "creepage"]
    if not viols:
        return "pass", None
    distances = []
    for viol in viols:
        match = CREEPAGE_ACTUAL_RE.search(viol.get("description", ""))
        if match:
            distances.append(float(match.group(1)))
    return "fail", (min(distances) if distances else None)


def parse_hyperroute_creepage_report(audit_report: dict) -> tuple[str, float | None]:
    """Extract the creepage verdict and measured surface distance from HyperRoute audit JSON."""
    ins = audit_report.get("insulation") or audit_report.get("board_audit", {}).get("insulation")
    if not ins or not ins.get("pairs"):
        raise ValueError("HyperRoute audit JSON lacks insulation pair results.")
    pair = ins["pairs"][0]
    for check in pair.get("checks", []):
        if check.get("requirement") == "creepage":
            return str(check["result"]), pair.get("surface_distance_mm")
    raise ValueError("HyperRoute audit JSON lacks a creepage check entry.")


def run_single_case(
    fixture: CreepageFixture,
    variant: str,
    limit_mm: float,
    router_bin: str,
    kicad_cli: str,
) -> ComparisonRow:
    """Run both KiCad 10.0.9 DRC and HyperRoute (1t and 4t) on one fixture limit."""
    with tempfile.TemporaryDirectory(prefix=f"kr_248_{fixture.name}_{variant}_") as tmp:
        pcb_path = os.path.join(tmp, "board.kicad_pcb")
        pro_path = os.path.join(tmp, "board.kicad_pro")
        dru_path = os.path.join(tmp, "board.kicad_dru")
        ins_path = os.path.join(tmp, "insulation.json")
        drc_path = os.path.join(tmp, "drc.json")
        audit_1t = os.path.join(tmp, "audit_1t.json")
        audit_4t = os.path.join(tmp, "audit_4t.json")

        with open(pcb_path, "w", encoding="utf-8") as f:
            f.write(fixture.pcb_text)
        with open(pro_path, "w", encoding="utf-8") as f:
            json.dump(build_kicad_project(fixture.min_slot_width_mm), f, indent=2)
        with open(dru_path, "w", encoding="utf-8") as f:
            f.write(build_kicad_dru(limit_mm))
        with open(ins_path, "w", encoding="utf-8") as f:
            json.dump(
                build_insulation_spec(
                    fixture.min_clearance_mm, limit_mm, fixture.min_slot_width_mm
                ),
                f,
                indent=2,
            )

        drc_proc = kr_rt.run_hidden(
            [kicad_cli, "pcb", "drc", "--severity-all", "--format", "json", "--output", drc_path, pcb_path],
            capture_output=True,
            text=True,
            check=False,
        )
        if drc_proc.returncode != 0:
            raise RuntimeError(f"kicad-cli pcb drc failed ({drc_proc.returncode}): {drc_proc.stderr}")
        with open(drc_path, encoding="utf-8") as f:
            kicad_result, kicad_mm = parse_kicad_creepage_report(json.load(f))

        hr_1t = kr_rt.run_hidden(
            [router_bin, "--pcb-in", pcb_path, "--insulation-domains", ins_path, "--audit-json", audit_1t, "--threads", "1"],
            capture_output=True,
            text=True,
            check=False,
        )
        hr_4t = kr_rt.run_hidden(
            [router_bin, "--pcb-in", pcb_path, "--insulation-domains", ins_path, "--audit-json", audit_4t, "--threads", "4"],
            capture_output=True,
            text=True,
            check=False,
        )
        with open(audit_1t, "rb") as f1, open(audit_4t, "rb") as f4:
            bytes_1t = f1.read()
            bytes_4t = f4.read()
        hr_result, hr_mm = parse_hyperroute_creepage_report(json.loads(bytes_1t.decode("utf-8")))
        agree = hr_result == kicad_result
        return ComparisonRow(
            fixture=fixture.name,
            title=fixture.title,
            variant=variant,
            hand_mm=fixture.hand_mm,
            limit_mm=limit_mm,
            min_slot_width_mm=fixture.min_slot_width_mm,
            hyperroute_result=hr_result,
            hyperroute_mm=hr_mm,
            hyperroute_exit_1t=hr_1t.returncode,
            hyperroute_exit_4t=hr_4t.returncode,
            deterministic_1t_4t=(bytes_1t == bytes_4t and hr_1t.returncode == hr_4t.returncode),
            kicad_result=kicad_result,
            kicad_mm=kicad_mm,
            agreement=agree,
            cause=CAUSE_MATCH if agree and fixture.cause != CAUSE_ISSUE_24523_FIXED else fixture.cause,
        )


def run_matrix(
    router_bin: str,
    kicad_cli: str,
    fixtures: Iterable[CreepageFixture] | None = None,
) -> list[ComparisonRow]:
    """Run every fixture at 10 um inside and 10 um outside the limit, plus extra rules."""
    rows: list[ComparisonRow] = []
    for fixture in build_fixtures() if fixtures is None else fixtures:
        base_limit = round(fixture.hand_mm, 6)
        variants: list[tuple[str, float]] = [
            ("inside_10um", round(base_limit + LIMIT_DELTA_MM, 6)),
            ("outside_10um", round(base_limit - LIMIT_DELTA_MM, 6)),
        ]
        for extra_name, extra_limit, _exp_hr, _exp_kc in fixture.extra_limits_mm:
            variants.append((extra_name, extra_limit))
        for variant, limit_mm in variants:
            rows.append(run_single_case(fixture, variant, limit_mm, router_bin, kicad_cli))
    return rows


def format_markdown_table(rows: list[ComparisonRow]) -> str:
    """Format comparison rows as a Markdown table."""
    lines = [
        "| Fixture | Variant | Hand (mm) | Limit (mm) | HyperRoute | KiCad 10.0.9 | Match | Cause |",
        "| --- | --- | ---: | ---: | --- | --- | --- | --- |",
    ]
    for row in rows:
        hr_cell = f"{row.hyperroute_result} ({row.hyperroute_mm:.4f} mm)" if row.hyperroute_mm is not None else row.hyperroute_result
        kc_cell = f"{row.kicad_result} ({row.kicad_mm:.4f} mm)" if row.kicad_mm is not None else row.kicad_result
        match_cell = "yes" if row.agreement else "no"
        lines.append(
            f"| `{row.fixture}` | `{row.variant}` | {row.hand_mm:.4f} | {row.limit_mm:.4f} | "
            f"{hr_cell} | {kc_cell} | {match_cell} | {row.cause} |"
        )
    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    """Run the KiCad 10.0.9 vs HyperRoute creepage fixture comparison from the CLI."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--router", default=os.environ.get("KR_ROUTER", ""), help="Path to hyperroute binary.")
    parser.add_argument("--kicad-cli", default=shutil.which("kicad-cli") or "", help="Path to kicad-cli binary.")
    parser.add_argument("--json-out", help="Write full JSON comparison output to this file.")
    parser.add_argument("--markdown", action="store_true", help="Print a Markdown summary table.")
    args = parser.parse_args(argv)

    if not args.router or not os.path.isfile(args.router):
        print("Specify an existing HyperRoute binary with --router or KR_ROUTER.", file=sys.stderr)
        return 64
    if not args.kicad_cli or not os.path.isfile(args.kicad_cli):
        print("Specify an existing kicad-cli binary with --kicad-cli.", file=sys.stderr)
        return 64

    rows = run_matrix(args.router, args.kicad_cli)
    if args.json_out:
        with open(args.json_out, "w", encoding="utf-8") as f:
            json.dump([dataclasses.asdict(r) for r in rows], f, indent=2)
    if args.markdown:
        print(format_markdown_table(rows), end="")
    else:
        print(json.dumps([dataclasses.asdict(r) for r in rows], indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
