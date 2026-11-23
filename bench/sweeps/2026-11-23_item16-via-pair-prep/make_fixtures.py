#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Generate synthetic regression fixtures for plan item 16 / roadmap step 26.

Produces six small self-contained fixtures under `fixtures/` (each with `.kicad_pcb`,
`.kicad_pro`, `.dsn`, `before.ses`, and one or more `after_*.ses` variants) plus
`fixtures/manifest.json` binding every file by SHA-256 and expected oracle verdict.

Sub-commands:
  generate [--out DIR]    Generate fixtures and manifest.json.
  check    [--out DIR]    Verify every committed fixture file matches the deterministic generator.
"""
import argparse
import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_OUT = os.path.join(HERE, "fixtures")

# Project fabrication minima, also used by the offline oracle (millimetres).
MIN_VIA_DIAMETER_MM = 0.6
MIN_DRILL_MM = 0.3
MIN_ANNULUS_MM = 0.1

# Common board box: [100, 120] x [90, 106] mm in KiCad coordinates (y down).
BOARD_X0, BOARD_Y0, BOARD_X1, BOARD_Y1 = 100.0, 90.0, 120.0, 106.0


def _ses_coord(mm):
    return int(round(mm * 10000.0))


def _dsn_um(mm):
    v = mm * 1000.0
    return str(int(round(v))) if abs(v - round(v)) < 1e-6 else f"{v:.3f}"


def _uuid(seed_idx, item_idx):
    return f"16161616-{seed_idx:04x}-4000-8000-{item_idx:012x}"


def _kicad_pro():
    return {
        "board": {
            "design_settings": {
                "meta": {"version": 2},
                "rule_severities": {
                    "annular_width": "error",
                    "clearance": "error",
                    "copper_edge_clearance": "error",
                    "hole_clearance": "error",
                    "hole_to_hole": "error",
                    "shorting_items": "error",
                    "track_width": "error",
                    "via_diameter": "error",
                },
                "rules": {
                    "min_clearance": 0.2,
                    "min_copper_edge_clearance": 0.5,
                    "min_hole_clearance": 0.25,
                    "min_hole_to_hole": 0.25,
                    "min_through_hole_diameter": MIN_DRILL_MM,
                    "min_track_width": 0.25,
                    "min_via_annular_width": MIN_ANNULUS_MM,
                    "min_via_diameter": MIN_VIA_DIAMETER_MM,
                },
            }
        },
        "meta": {"filename": "fixture.kicad_pro", "version": 3},
        "net_settings": {
            "classes": [
                {
                    "bus_width": 12,
                    "clearance": 0.2,
                    "diff_pair_gap": 0.25,
                    "diff_pair_via_gap": 0.25,
                    "diff_pair_width": 0.2,
                    "line_style": 0,
                    "microvia_diameter": 0.3,
                    "microvia_drill": 0.1,
                    "name": "Default",
                    "pcb_color": "rgba(0, 0, 0, 0.000)",
                    "priority": 2147483647,
                    "schematic_color": "rgba(0, 0, 0, 0.000)",
                    "track_width": 0.25,
                    "via_diameter": 0.6,
                    "via_drill": 0.3,
                    "wire_width": 6,
                }
            ],
            "meta": {"version": 4},
        },
    }


def _kicad_pcb(seed_idx, layers, nets, pads):
    """Build a minimal valid KiCad 10 `.kicad_pcb` with TH and F.Cu SMD pads."""
    layer_ids = {"F.Cu": 0, "In1.Cu": 4, "In2.Cu": 6, "B.Cu": 2}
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
    ]
    for lname in layers:
        lines.append(f'\t\t({layer_ids[lname]} "{lname}" signal)')
    lines.extend([
        '\t\t(1 "F.Mask" user)',
        '\t\t(3 "B.Mask" user)',
        '\t\t(13 "F.Paste" user)',
        '\t\t(15 "B.Paste" user)',
        '\t\t(5 "F.SilkS" user "F.Silkscreen")',
        '\t\t(7 "B.SilkS" user "B.Silkscreen")',
        '\t\t(25 "Edge.Cuts" user)',
        '\t\t(31 "F.CrtYd" user "F.Courtyard")',
        '\t\t(29 "B.CrtYd" user "B.Courtyard")',
        '\t\t(35 "F.Fab" user)',
        '\t\t(33 "B.Fab" user)',
        "\t)",
        "\t(setup",
        "\t\t(pad_to_mask_clearance 0)",
        "\t\t(allow_soldermask_bridges_in_footprints no)",
        "\t)",
        '\t(net 0 "")',
    ])
    net_code = {name: i + 1 for i, name in enumerate(nets)}
    for name in nets:
        lines.append(f'\t(net {net_code[name]} "{name}")')

    lines.extend([
        "\t(gr_rect",
        f"\t\t(start {BOARD_X0:g} {BOARD_Y0:g})",
        f"\t\t(end {BOARD_X1:g} {BOARD_Y1:g})",
        "\t\t(stroke",
        "\t\t\t(width 0.1)",
        "\t\t\t(type solid)",
        "\t\t)",
        "\t\t(fill none)",
        '\t\t(layer "Edge.Cuts")',
        f'\t\t(uuid "{_uuid(seed_idx, 1)}")',
        "\t)",
    ])

    for k, p in enumerate(pads, start=1):
        base = k * 10
        kind = p["kind"]  # "th" or "smd"
        fp_name = "Synthetic:TH1" if kind == "th" else "Synthetic:SMD1"
        attr = "through_hole" if kind == "th" else "smd"
        lines.extend([
            f'\t(footprint "{fp_name}"',
            '\t\t(layer "F.Cu")',
            f'\t\t(uuid "{_uuid(seed_idx, base)}")',
            f"\t\t(at {p['x']:g} {p['y']:g})",
            f'\t\t(property "Reference" "{p["ref"]}"',
            "\t\t\t(at 0 -1.5 0)",
            '\t\t\t(layer "F.SilkS")',
            f'\t\t\t(uuid "{_uuid(seed_idx, base + 1)}")',
            "\t\t\t(effects (font (size 1 1) (thickness 0.15)))",
            "\t\t)",
            f'\t\t(property "Value" "{p["ref"]}"',
            "\t\t\t(at 0 1.5 0)",
            '\t\t\t(layer "F.Fab")',
            f'\t\t\t(uuid "{_uuid(seed_idx, base + 2)}")',
            "\t\t\t(effects (font (size 1 1) (thickness 0.15)))",
            "\t\t)",
            f"\t\t(attr {attr})",
        ])
        if kind == "th":
            lines.extend([
                '\t\t(pad "1" thru_hole circle',
                "\t\t\t(at 0 0)",
                "\t\t\t(size 1.6 1.6)",
                "\t\t\t(drill 0.8)",
                '\t\t\t(layers "*.Cu" "*.Mask")',
                f'\t\t\t(net {net_code[p["net"]]} "{p["net"]}")',
                f'\t\t\t(uuid "{_uuid(seed_idx, base + 3)}")',
                "\t\t)",
            ])
        else:
            lines.extend([
                '\t\t(pad "1" smd rect',
                "\t\t\t(at 0 0)",
                "\t\t\t(size 1.0 1.0)",
                '\t\t\t(layers "F.Cu" "F.Mask" "F.Paste")',
                f'\t\t\t(net {net_code[p["net"]]} "{p["net"]}")',
                f'\t\t\t(uuid "{_uuid(seed_idx, base + 3)}")',
                "\t\t)",
            ])
        lines.append("\t)")

    lines.append(")")
    return "\n".join(lines) + "\n"


def _via_padstack_name(layers):
    return f"Via[0-{len(layers) - 1}]_600:300_um"


def _dsn(name, layers, nets, pads):
    """Build a matching Specctra `.dsn` (resolution um 10, unit um, y up)."""
    via_ps = _via_padstack_name(layers)
    x0, x1 = _dsn_um(BOARD_X0), _dsn_um(BOARD_X1)
    y0, y1 = _dsn_um(-BOARD_Y1), _dsn_um(-BOARD_Y0)
    lines = [
        f"(pcb {name}.dsn",
        '  (parser (string_quote ") (space_in_quoted_tokens on) (host_cad "item16-prep"))',
        "  (resolution um 10)",
        "  (unit um)",
        "  (structure",
    ]
    for i, lname in enumerate(layers):
        lines.append(f"    (layer {lname} (type signal) (property (index {i})))")
    lines.append(f"    (boundary (path pcb 0  {x0} {y0}  {x1} {y0}  {x1} {y1}  {x0} {y1}  {x0} {y0}))")
    lines.append(f'    (via "{via_ps}")')
    lines.append("    (rule (width 250) (clearance 200))")
    lines.append("  )")
    lines.append("  (placement")
    for p in pads:
        img = "TH1" if p["kind"] == "th" else "SMD1"
        lines.append(f"    (component {img} (place {p['ref']} {_dsn_um(p['x'])} {_dsn_um(-p['y'])} front 0))")
    lines.append("  )")
    lines.append("  (library")
    lines.append("    (image TH1 (pin Round[A]Pad_1600_um 1 0 0))")
    lines.append("    (image SMD1 (pin Rect[T]Pad_1000x1000_um 1 0 0))")
    th_shapes = " ".join(f"(shape (circle {l} 1600))" for l in layers)
    lines.append(f"    (padstack Round[A]Pad_1600_um {th_shapes} (attach off))")
    lines.append("    (padstack Rect[T]Pad_1000x1000_um (shape (rect F.Cu -500 -500 500 500)) (attach off))")
    via_shapes = " ".join(f"(shape (circle {l} 600))" for l in layers)
    lines.append(f'    (padstack "{via_ps}" {via_shapes} (attach off))')
    lines.append("  )")
    lines.append("  (network")
    for nname in nets:
        pins = " ".join(f"{p['ref']}-1" for p in pads if p["net"] == nname)
        lines.append(f'    (net "{nname}" (pins {pins}))')
    lines.append("  )")
    lines.append("  (wiring)")
    lines.append(")")
    return "\n".join(lines) + "\n"


def _ses(name, layers, net_routes):
    """Build a Specctra `.ses` (resolution um 10, KiCad mm inputs converted to DSN y-up)."""
    via_ps = _via_padstack_name(layers)
    has_vias = any(r.get("vias") for r in net_routes.values())
    lines = [
        f"(session {name}.ses",
        f"  (base_design {name}.dsn)",
        "  (routes",
        "    (resolution um 10)",
        "    (parser",
        '      (host_cad "item16-prep")',
        "    )",
        "    (library_out",
    ]
    if has_vias:
        lines.append(f"      (padstack {via_ps}")
        for l in layers:
            lines.append(f"        (shape (circle {l} 6000 0 0))")
        lines.append("        (attach off)")
        lines.append("      )")
    lines.append("    )")
    lines.append("    (network_out")
    for nname, nr in net_routes.items():
        if not nr.get("wires") and not nr.get("vias"):
            continue
        lines.append(f"      (net {nname}")
        for layer, width_mm, pts in nr.get("wires", ()):
            coords = "  ".join(f"{_ses_coord(x)} {_ses_coord(-y)}" for x, y in pts)
            lines.append(f"        (wire (path {layer} {_ses_coord(width_mm)}  {coords}))")
        for vx, vy in nr.get("vias", ()):
            lines.append(f"        (via {via_ps} {_ses_coord(vx)} {_ses_coord(-vy)})")
        lines.append("      )")
    lines.extend(["    )", "  )", ")"])
    return "\n".join(lines) + "\n"


def fixture_definitions():
    """Return the six synthetic item-16 regression fixture specs."""
    l2 = ["F.Cu", "B.Cu"]
    l4 = ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"]

    f1_blk = {"wires": [("F.Cu", 0.25, [(110.0, 96.0), (110.0, 100.0)])], "vias": []}
    f1 = {
        "id": "f1_th_only_via_pair",
        "seed": 1,
        "title": "Through-hole-only mid-route via pair with clean single-layer detour",
        "models_evidence": "interf_u /MA2 (4->0), /MA16, /D1, /MATCHL, /MD1, /WR- (2->0); pic_programmer Net-(R13-Pad1)",
        "layers": l2,
        "nets": ["N_TH", "N_BLK"],
        "pads": [
            {"ref": "T1", "kind": "th", "net": "N_TH", "x": 104.0, "y": 98.0},
            {"ref": "T2", "kind": "th", "net": "N_TH", "x": 116.0, "y": 98.0},
            {"ref": "B1", "kind": "smd", "net": "N_BLK", "x": 110.0, "y": 96.0},
            {"ref": "B2", "kind": "smd", "net": "N_BLK", "x": 110.0, "y": 100.0},
        ],
        "before": {
            "N_BLK": f1_blk,
            "N_TH": {
                "wires": [
                    ("F.Cu", 0.25, [(104.0, 98.0), (108.0, 98.0)]),
                    ("B.Cu", 0.25, [(108.0, 98.0), (112.0, 98.0)]),
                    ("F.Cu", 0.25, [(112.0, 98.0), (116.0, 98.0)]),
                ],
                "vias": [(108.0, 98.0), (112.0, 98.0)],
            },
        },
        "scenarios": [
            {
                "id": "after_good",
                "description": "Remove both vias via a legal F.Cu detour around N_BLK.",
                "routes": {
                    "N_BLK": f1_blk,
                    "N_TH": {
                        "wires": [("F.Cu", 0.25, [(104.0, 98.0), (104.0, 93.0), (116.0, 93.0), (116.0, 98.0)])],
                        "vias": [],
                    },
                },
                "expected": {
                    "verdict": "accept_via_reduction",
                    "via_delta": -2,
                    "connectivity_preserved": True,
                    "drc_clean": True,
                    "genuine_improvement": True,
                },
            },
            {
                "id": "after_bad_deleted_vias",
                "description": "Delete both vias while leaving F.Cu/B.Cu segments floating (0 DRC, open net).",
                "routes": {
                    "N_BLK": f1_blk,
                    "N_TH": {
                        "wires": [
                            ("F.Cu", 0.25, [(104.0, 98.0), (108.0, 98.0)]),
                            ("B.Cu", 0.25, [(108.0, 98.0), (112.0, 98.0)]),
                            ("F.Cu", 0.25, [(112.0, 98.0), (116.0, 98.0)]),
                        ],
                        "vias": [],
                    },
                },
                "expected": {
                    "verdict": "reject_disconnected_layer_bridge",
                    "via_delta": -2,
                    "connectivity_preserved": False,
                    "drc_clean": True,
                    "genuine_improvement": False,
                },
            },
            {
                "id": "after_bad_clearance",
                "description": "Remove both vias by routing straight across N_BLK on F.Cu (short).",
                "routes": {
                    "N_BLK": f1_blk,
                    "N_TH": {
                        "wires": [("F.Cu", 0.25, [(104.0, 98.0), (116.0, 98.0)])],
                        "vias": [],
                    },
                },
                "expected": {
                    "verdict": "reject_drc_violation",
                    "via_delta": -2,
                    "connectivity_preserved": True,
                    "drc_clean": False,
                    "genuine_improvement": False,
                },
            },
        ],
    }

    f2_bars = {
        "N_BAR_B": {"wires": [("B.Cu", 0.25, [(106.75, 92.5), (106.75, 103.5)])], "vias": []},
        "N_BAR_F": {"wires": [("F.Cu", 0.25, [(113.25, 92.5), (113.25, 103.5)])], "vias": []},
    }
    f2 = {
        "id": "f2_th_only_pin_switch",
        "seed": 2,
        "title": "Through-hole-only 3-pad net switching layers at an intermediate plated pin",
        "models_evidence": "pic_programmer /CLOCK-RB6 (3->0), /DATA-RB7, /VPP/MCLR; interf_u /MA15, /MD0, /PROG-, /PC-RD",
        "layers": l2,
        "nets": ["N_TH3", "N_BAR_B", "N_BAR_F"],
        "pads": [
            {"ref": "T1", "kind": "th", "net": "N_TH3", "x": 103.5, "y": 98.0},
            {"ref": "T2", "kind": "th", "net": "N_TH3", "x": 110.0, "y": 98.0},
            {"ref": "T3", "kind": "th", "net": "N_TH3", "x": 116.5, "y": 98.0},
            {"ref": "A1", "kind": "th", "net": "N_BAR_B", "x": 106.75, "y": 92.5},
            {"ref": "A2", "kind": "th", "net": "N_BAR_B", "x": 106.75, "y": 103.5},
            {"ref": "C1", "kind": "th", "net": "N_BAR_F", "x": 113.25, "y": 92.5},
            {"ref": "C2", "kind": "th", "net": "N_BAR_F", "x": 113.25, "y": 103.5},
        ],
        "before": {
            **f2_bars,
            "N_TH3": {
                "wires": [
                    ("F.Cu", 0.25, [(103.5, 98.0), (110.0, 98.0), (111.6, 98.0)]),
                    ("B.Cu", 0.25, [(111.6, 98.0), (116.5, 98.0)]),
                ],
                "vias": [(111.6, 98.0)],
            },
        },
        "scenarios": [
            {
                "id": "after_good",
                "description": "Switch from F.Cu to B.Cu through the plated hole of T2-1 (0 vias).",
                "routes": {
                    **f2_bars,
                    "N_TH3": {
                        "wires": [
                            ("F.Cu", 0.25, [(103.5, 98.0), (110.0, 98.0)]),
                            ("B.Cu", 0.25, [(110.0, 98.0), (116.5, 98.0)]),
                        ],
                        "vias": [],
                    },
                },
                "expected": {
                    "verdict": "accept_via_reduction",
                    "via_delta": -1,
                    "connectivity_preserved": True,
                    "drc_clean": True,
                    "genuine_improvement": True,
                },
            },
            {
                "id": "after_bad_dropped_branch",
                "description": "Drop the T2-1..T3-1 branch to eliminate the via (0 DRC, T3-1 open).",
                "routes": {
                    **f2_bars,
                    "N_TH3": {
                        "wires": [("F.Cu", 0.25, [(103.5, 98.0), (110.0, 98.0)])],
                        "vias": [],
                    },
                },
                "expected": {
                    "verdict": "reject_dropped_branch",
                    "via_delta": -1,
                    "connectivity_preserved": False,
                    "drc_clean": True,
                    "genuine_improvement": False,
                },
            },
        ],
    }

    f3_fixed = {
        "N_BLK": {"wires": [("In1.Cu", 0.25, [(110.0, 96.0), (110.0, 100.0)])], "vias": []},
        "N_TOP_WALL": {"wires": [("F.Cu", 0.25, [(106.5, 91.1), (106.5, 104.9)])], "vias": []},
    }
    f3 = {
        "id": "f3_signal_trunk_via_pair_4l",
        "seed": 3,
        "title": "4-layer SMD-to-TH signal trunk keeping 1 escape via while removing a mid-route via pair",
        "models_evidence": "coldfire /UTXD0 (6->1), /RSTI- (6->1), /URXD0..2 (4->1); video /DQ1 (15->7), /TVB0 (6->1)",
        "layers": l4,
        "nets": ["N_SIG", "N_BLK", "N_TOP_WALL"],
        "pads": [
            {"ref": "U1", "kind": "smd", "net": "N_SIG", "x": 103.5, "y": 98.0},
            {"ref": "J1", "kind": "th", "net": "N_SIG", "x": 116.5, "y": 98.0},
            {"ref": "K1", "kind": "th", "net": "N_BLK", "x": 110.0, "y": 96.0},
            {"ref": "K2", "kind": "th", "net": "N_BLK", "x": 110.0, "y": 100.0},
            {"ref": "F1", "kind": "smd", "net": "N_TOP_WALL", "x": 106.5, "y": 91.1},
            {"ref": "F2", "kind": "smd", "net": "N_TOP_WALL", "x": 106.5, "y": 104.9},
        ],
        "before": {
            **f3_fixed,
            "N_SIG": {
                "wires": [
                    ("F.Cu", 0.25, [(103.5, 98.0), (105.0, 98.0)]),
                    ("In1.Cu", 0.25, [(105.0, 98.0), (108.0, 98.0)]),
                    ("In2.Cu", 0.25, [(108.0, 98.0), (112.0, 98.0)]),
                    ("In1.Cu", 0.25, [(112.0, 98.0), (116.5, 98.0)]),
                ],
                "vias": [(105.0, 98.0), (108.0, 98.0), (112.0, 98.0)],
            },
        },
        "scenarios": [
            {
                "id": "after_good",
                "description": "Keep the 1 SMD escape via and detour cleanly on In1.Cu (3->1 vias).",
                "routes": {
                    **f3_fixed,
                    "N_SIG": {
                        "wires": [
                            ("F.Cu", 0.25, [(103.5, 98.0), (105.0, 98.0)]),
                            ("In1.Cu", 0.25, [(105.0, 98.0), (108.0, 93.0), (112.0, 93.0), (116.5, 98.0)]),
                        ],
                        "vias": [(105.0, 98.0)],
                    },
                },
                "expected": {
                    "verdict": "accept_via_reduction",
                    "via_delta": -2,
                    "connectivity_preserved": True,
                    "drc_clean": True,
                    "genuine_improvement": True,
                },
            },
            {
                "id": "after_bad_gap",
                "description": "Same 1-via detour stopping 175 um short of J1-1 copper (0 DRC, open).",
                "routes": {
                    **f3_fixed,
                    "N_SIG": {
                        "wires": [
                            ("F.Cu", 0.25, [(103.5, 98.0), (105.0, 98.0)]),
                            ("In1.Cu", 0.25, [(105.0, 98.0), (108.0, 93.0), (112.0, 93.0), (115.4, 98.0)]),
                        ],
                        "vias": [(105.0, 98.0)],
                    },
                },
                "expected": {
                    "verdict": "reject_disconnected_gap",
                    "via_delta": -2,
                    "connectivity_preserved": False,
                    "drc_clean": True,
                    "genuine_improvement": False,
                },
            },
        ],
    }

    f4_blk = {"wires": [("F.Cu", 0.25, [(112.5, 96.5), (112.5, 99.5)])], "vias": []}
    f4 = {
        "id": "f4_smd_same_layer_bounce",
        "seed": 4,
        "title": "All-SMD F.Cu net with removable via pair and SMD-as-TH layer-switch trap",
        "models_evidence": "coldfire /ALLPST (2->0); multichannel_mixer Net-(C25-Pad1) (2->0), Net-(IC4A-OUT) (4->0)",
        "layers": l2,
        "nets": ["N_SMD", "N_BLK"],
        "pads": [
            {"ref": "S1", "kind": "smd", "net": "N_SMD", "x": 103.5, "y": 98.0},
            {"ref": "S2", "kind": "smd", "net": "N_SMD", "x": 108.5, "y": 98.0},
            {"ref": "S3", "kind": "smd", "net": "N_SMD", "x": 116.5, "y": 98.0},
            {"ref": "B1", "kind": "smd", "net": "N_BLK", "x": 112.5, "y": 96.5},
            {"ref": "B2", "kind": "smd", "net": "N_BLK", "x": 112.5, "y": 99.5},
        ],
        "before": {
            "N_BLK": f4_blk,
            "N_SMD": {
                "wires": [
                    ("F.Cu", 0.25, [(103.5, 98.0), (108.5, 98.0), (110.5, 98.0)]),
                    ("B.Cu", 0.25, [(110.5, 98.0), (114.5, 98.0)]),
                    ("F.Cu", 0.25, [(114.5, 98.0), (116.5, 98.0)]),
                ],
                "vias": [(110.5, 98.0), (114.5, 98.0)],
            },
        },
        "scenarios": [
            {
                "id": "after_good",
                "description": "Detour cleanly on F.Cu above B1-1 (0 vias).",
                "routes": {
                    "N_BLK": f4_blk,
                    "N_SMD": {
                        "wires": [
                            ("F.Cu", 0.25, [(103.5, 98.0), (108.5, 98.0), (108.5, 93.5), (116.5, 93.5), (116.5, 98.0)])
                        ],
                        "vias": [],
                    },
                },
                "expected": {
                    "verdict": "accept_via_reduction",
                    "via_delta": -2,
                    "connectivity_preserved": True,
                    "drc_clean": True,
                    "genuine_improvement": True,
                },
            },
            {
                "id": "after_bad_smd_switch",
                "description": "Treat F.Cu-only SMD pads S2-1/S3-1 as plated layer switches onto B.Cu (0 DRC, S3-1 open).",
                "routes": {
                    "N_BLK": f4_blk,
                    "N_SMD": {
                        "wires": [
                            ("F.Cu", 0.25, [(103.5, 98.0), (108.5, 98.0)]),
                            ("B.Cu", 0.25, [(108.5, 98.0), (116.5, 98.0)]),
                        ],
                        "vias": [],
                    },
                },
                "expected": {
                    "verdict": "reject_disconnected_smd_layer_switch",
                    "via_delta": -2,
                    "connectivity_preserved": False,
                    "drc_clean": True,
                    "genuine_improvement": False,
                },
            },
        ],
    }

    f5_wall = {"wires": [("F.Cu", 0.25, [(110.0, 91.1), (110.0, 104.9)])], "vias": []}
    f5_before = {
        "N_WALL": f5_wall,
        "N_SIG": {
            "wires": [
                ("F.Cu", 0.25, [(104.0, 98.0), (108.0, 98.0)]),
                ("B.Cu", 0.25, [(108.0, 98.0), (112.0, 98.0)]),
                ("F.Cu", 0.25, [(112.0, 98.0), (116.0, 98.0)]),
            ],
            "vias": [(108.0, 98.0), (112.0, 98.0)],
        },
    }
    f5 = {
        "id": "f5_necessary_via_pair_keep",
        "seed": 5,
        "title": "Negative control: physically mandatory via pair crossing a full-height F.Cu barrier",
        "models_evidence": "Non-removable crossings on interf_u, coldfire, and video where single-layer detour is illegal",
        "layers": l2,
        "nets": ["N_SIG", "N_WALL"],
        "pads": [
            {"ref": "S1", "kind": "smd", "net": "N_SIG", "x": 104.0, "y": 98.0},
            {"ref": "S2", "kind": "smd", "net": "N_SIG", "x": 116.0, "y": 98.0},
            {"ref": "W1", "kind": "smd", "net": "N_WALL", "x": 110.0, "y": 91.1},
            {"ref": "W2", "kind": "smd", "net": "N_WALL", "x": 110.0, "y": 104.9},
        ],
        "before": f5_before,
        "scenarios": [
            {
                "id": "after_unchanged",
                "description": "Keep the necessary via pair intact (clean and connected, no reduction).",
                "routes": f5_before,
                "expected": {
                    "verdict": "reject_no_improvement",
                    "via_delta": 0,
                    "connectivity_preserved": True,
                    "drc_clean": True,
                    "genuine_improvement": False,
                },
            },
            {
                "id": "after_bad_cut_wall",
                "description": "Eliminate vias by shorting across the full-height F.Cu barrier.",
                "routes": {
                    "N_WALL": f5_wall,
                    "N_SIG": {"wires": [("F.Cu", 0.25, [(104.0, 98.0), (116.0, 98.0)])], "vias": []},
                },
                "expected": {
                    "verdict": "reject_drc_violation",
                    "via_delta": -2,
                    "connectivity_preserved": True,
                    "drc_clean": False,
                    "genuine_improvement": False,
                },
            },
            {
                "id": "after_bad_drop_via",
                "description": "Delete both vias leaving B.Cu crossing floating (0 DRC, open).",
                "routes": {
                    "N_WALL": f5_wall,
                    "N_SIG": {
                        "wires": [
                            ("F.Cu", 0.25, [(104.0, 98.0), (108.0, 98.0)]),
                            ("B.Cu", 0.25, [(108.0, 98.0), (112.0, 98.0)]),
                            ("F.Cu", 0.25, [(112.0, 98.0), (116.0, 98.0)]),
                        ],
                        "vias": [],
                    },
                },
                "expected": {
                    "verdict": "reject_disconnected_layer_bridge",
                    "via_delta": -2,
                    "connectivity_preserved": False,
                    "drc_clean": True,
                    "genuine_improvement": False,
                },
            },
        ],
    }

    f6_wall = {"wires": [("F.Cu", 0.25, [(110.0, 91.1), (110.0, 104.9)])], "vias": []}
    f6 = {
        "id": "f6_power_daisy_chain_guard",
        "seed": 6,
        "title": "Stripped-pour power net: same-layer daisy-chain consolidation vs layer-mismatch T-junction",
        "models_evidence": "coldfire GND/+3.3V (41->16, 40->16); video GND/+5V (89->53, 68->42); StickHub GND, /LC",
        "layers": l2,
        "nets": ["PWR", "N_WALL"],
        "pads": [
            {"ref": "P1", "kind": "smd", "net": "PWR", "x": 103.5, "y": 95.0},
            {"ref": "P2", "kind": "smd", "net": "PWR", "x": 103.5, "y": 98.0},
            {"ref": "P3", "kind": "smd", "net": "PWR", "x": 103.5, "y": 101.0},
            {"ref": "J1", "kind": "th", "net": "PWR", "x": 116.0, "y": 98.0},
            {"ref": "W1", "kind": "smd", "net": "N_WALL", "x": 110.0, "y": 91.1},
            {"ref": "W2", "kind": "smd", "net": "N_WALL", "x": 110.0, "y": 104.9},
        ],
        "before": {
            "N_WALL": f6_wall,
            "PWR": {
                "wires": [
                    ("F.Cu", 0.25, [(103.5, 95.0), (106.0, 95.0)]),
                    ("F.Cu", 0.25, [(103.5, 98.0), (106.0, 98.0)]),
                    ("F.Cu", 0.25, [(103.5, 101.0), (106.0, 101.0)]),
                    ("B.Cu", 0.25, [(106.0, 95.0), (106.0, 98.0), (106.0, 101.0)]),
                    ("B.Cu", 0.25, [(106.0, 98.0), (116.0, 98.0)]),
                ],
                "vias": [(106.0, 95.0), (106.0, 98.0), (106.0, 101.0)],
            },
        },
        "scenarios": [
            {
                "id": "after_good",
                "description": "Daisy-chain P1/P2/P3 on F.Cu into one shared via crossing under N_WALL (3->1 vias).",
                "routes": {
                    "N_WALL": f6_wall,
                    "PWR": {
                        "wires": [
                            ("F.Cu", 0.25, [(103.5, 95.0), (103.5, 98.0), (103.5, 101.0)]),
                            ("F.Cu", 0.25, [(103.5, 98.0), (106.0, 98.0)]),
                            ("B.Cu", 0.25, [(106.0, 98.0), (116.0, 98.0)]),
                        ],
                        "vias": [(106.0, 98.0)],
                    },
                },
                "expected": {
                    "verdict": "accept_via_reduction",
                    "via_delta": -2,
                    "connectivity_preserved": True,
                    "drc_clean": True,
                    "genuine_improvement": True,
                },
            },
            {
                "id": "after_bad_unlinked_t",
                "description": "Meet the B.Cu trunk from P3-1 on F.Cu at (108, 98) with no via (0 DRC, P3-1 open).",
                "routes": {
                    "N_WALL": f6_wall,
                    "PWR": {
                        "wires": [
                            ("F.Cu", 0.25, [(103.5, 95.0), (103.5, 98.0), (106.0, 98.0)]),
                            ("B.Cu", 0.25, [(106.0, 98.0), (116.0, 98.0)]),
                            ("F.Cu", 0.25, [(103.5, 101.0), (108.0, 101.0), (108.0, 98.0)]),
                        ],
                        "vias": [(106.0, 98.0)],
                    },
                },
                "expected": {
                    "verdict": "reject_disconnected_layer_bridge",
                    "via_delta": -2,
                    "connectivity_preserved": False,
                    "drc_clean": True,
                    "genuine_improvement": False,
                },
            },
        ],
    }

    return [f1, f2, f3, f4, f5, f6]


def render_fixture_files():
    """Return {relative_path: utf8_text} for every fixture file plus manifest.json."""
    files = {}
    manifest_entries = []

    for spec in fixture_definitions():
        fid = spec["id"]
        pcb_rel = f"{fid}/{fid}.kicad_pcb"
        pro_rel = f"{fid}/{fid}.kicad_pro"
        dsn_rel = f"{fid}/{fid}.dsn"
        before_rel = f"{fid}/before.ses"

        pro_obj = _kicad_pro()
        pro_obj["meta"]["filename"] = f"{fid}.kicad_pro"
        files[pcb_rel] = _kicad_pcb(spec["seed"], spec["layers"], spec["nets"], spec["pads"])
        files[pro_rel] = json.dumps(pro_obj, indent=2, sort_keys=True) + "\n"
        files[dsn_rel] = _dsn(fid, spec["layers"], spec["nets"], spec["pads"])
        files[before_rel] = _ses(fid, spec["layers"], spec["before"])

        before_vias = sum(len(net["vias"]) for net in spec["before"].values())
        scen_manifest = []
        for scen in spec["scenarios"]:
            sid = scen["id"]
            ses_rel = f"{fid}/{sid}.ses"
            files[ses_rel] = _ses(fid, spec["layers"], scen["routes"])
            scen_manifest.append({
                "id": sid,
                "description": scen["description"],
                "after_ses": f"{sid}.ses",
                "sha256": hashlib.sha256(files[ses_rel].encode("utf-8")).hexdigest(),
                "expected": {**scen["expected"], "via_before": before_vias,
                             "via_after": sum(len(net["vias"]) for net in scen["routes"].values())},
            })

        manifest_entries.append({
            "id": fid,
            "title": spec["title"],
            "models_evidence": spec["models_evidence"],
            "layers": spec["layers"],
            "kicad_pcb": f"{fid}.kicad_pcb",
            "kicad_pro": f"{fid}.kicad_pro",
            "dsn": f"{fid}.dsn",
            "before_ses": "before.ses",
            "sha256": {
                "kicad_pcb": hashlib.sha256(files[pcb_rel].encode("utf-8")).hexdigest(),
                "kicad_pro": hashlib.sha256(files[pro_rel].encode("utf-8")).hexdigest(),
                "dsn": hashlib.sha256(files[dsn_rel].encode("utf-8")).hexdigest(),
                "before_ses": hashlib.sha256(files[before_rel].encode("utf-8")).hexdigest(),
            },
            "scenarios": scen_manifest,
        })

    manifest = {
        "schema": 1,
        "plan_item": 16,
        "roadmap_step": 26,
        "note": "Synthetic regression fixtures for item 16 prep; no router code changed.",
        "fixtures": manifest_entries,
    }
    files["manifest.json"] = json.dumps(manifest, indent=2, sort_keys=True) + "\n"
    return files


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    g = sub.add_parser("generate", help="Write all synthetic fixtures and manifest.json.")
    g.add_argument("--out", default=DEFAULT_OUT)
    c = sub.add_parser("check", help="Verify committed fixtures match the generator.")
    c.add_argument("--out", default=DEFAULT_OUT)
    args = ap.parse_args(argv)

    expected = render_fixture_files()
    if args.cmd == "generate":
        for rel, content in sorted(expected.items()):
            path = os.path.join(args.out, *rel.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(content)
        print(f"generated {len(expected)} files under {args.out}")
        return 0

    mismatches = []
    for rel, content in sorted(expected.items()):
        path = os.path.join(args.out, *rel.split("/"))
        if not os.path.isfile(path):
            mismatches.append(f"missing: {rel}")
            continue
        with open(path, encoding="utf-8") as f:
            if f.read() != content:
                mismatches.append(f"differs: {rel}")
    if mismatches:
        for m in mismatches:
            print(m, file=sys.stderr)
        return 1
    print(f"OK: {len(expected)} fixture files match generator")
    return 0


if __name__ == "__main__":
    sys.exit(main())
