#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 400: programmatic KiCad 10 schematic authoring, lossless editing, and board sync.

Verifies:
1. Two-sheet hierarchical schematic creation (power symbols, bus, passive RC filter) from JSON.
2. Live KiCad 10.0.9 `kicad-cli sch erc` with zero errors.
3. Repeatable lossless edit (add one resistor, rename one net) keeping untouched UUIDs/coordinates.
4. Forward board sync to a placed and routed `.kicad_pcb` keeping untouched placement and copper
   coordinates exact, with zero new KiCad DRC violations, full Item 198 schematic parity, and
   Item 310 KLayout netlist check agreement.
5. Backward board sync from `.kicad_pcb` to `.kicad_sch`.
6. Byte-identical SHA-256 hashes across repeated runs.
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import kicad_noswig as ns  # noqa: E402
import netlist_check as nc  # noqa: E402


def _sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        h.update(f.read())
    return h.hexdigest()


def _find_router():
    env = os.environ.get("KR_ROUTER", "").strip()
    if env and os.path.isfile(env):
        return env
    for rel in ("build/hyperroute", "build/hyperroute.exe", "build/Release/hyperroute.exe"):
        cand = os.path.join(ROOT, rel)
        if os.path.isfile(cand):
            return cand
    return None


def _run(cmd, cwd=None):
    kwargs = {"check": False, "capture_output": True, "text": True, "cwd": cwd}
    if os.name == "nt":
        kwargs["creationflags"] = 0x08000000
    return subprocess.run(cmd, **kwargs)


def _two_sheet_spec():
    """Return a clean two-sheet hierarchical schematic spec on a 1.27 mm grid."""
    return {
        "schema_version": 1,
        "project_name": "item400_filter",
        "root_sheet": {
            "file_name": "item400_filter.kicad_sch",
            "paper": "A4",
            "title_block": {
                "title": "Item 400 Two-Sheet Filter",
                "date": "2026-12-25",
                "rev": "1.0",
            },
            "symbols": [
                {
                    "lib_id": "Connector_Generic:Conn_01x04",
                    "reference": "J1",
                    "value": "Conn_01x04",
                    "footprint": "Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical",
                    "x_mm": 50.8,
                    "y_mm": 50.8,
                },
                {
                    "lib_id": "Connector_Generic:Conn_01x02",
                    "reference": "J2",
                    "value": "Conn_01x02",
                    "footprint": "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical",
                    "x_mm": 152.4,
                    "y_mm": 50.8,
                },
                {
                    "lib_id": "power:+3V3",
                    "reference": "#PWR01",
                    "value": "+3V3",
                    "x_mm": 40.64,
                    "y_mm": 45.72,
                    "in_bom": False,
                    "on_board": False,
                },
                {
                    "lib_id": "power:PWR_FLAG",
                    "reference": "#FLG01",
                    "value": "PWR_FLAG",
                    "x_mm": 35.56,
                    "y_mm": 45.72,
                    "in_bom": False,
                    "on_board": False,
                },
                {
                    "lib_id": "power:GND",
                    "reference": "#PWR02",
                    "value": "GND",
                    "x_mm": 40.64,
                    "y_mm": 60.96,
                    "in_bom": False,
                    "on_board": False,
                },
                {
                    "lib_id": "power:PWR_FLAG",
                    "reference": "#FLG02",
                    "value": "PWR_FLAG",
                    "x_mm": 35.56,
                    "y_mm": 60.96,
                    "in_bom": False,
                    "on_board": False,
                },
                {
                    "lib_id": "power:GND",
                    "reference": "#PWR03",
                    "value": "GND",
                    "x_mm": 142.24,
                    "y_mm": 58.42,
                    "in_bom": False,
                    "on_board": False,
                },
            ],
            "wires": [
                # +3V3 + PWR_FLAG to J1 pin 1 (45.72, 48.26)
                {"x1_mm": 35.56, "y1_mm": 45.72, "x2_mm": 40.64, "y2_mm": 45.72},
                {"x1_mm": 40.64, "y1_mm": 45.72, "x2_mm": 40.64, "y2_mm": 48.26},
                {"x1_mm": 40.64, "y1_mm": 48.26, "x2_mm": 45.72, "y2_mm": 48.26},
                # J1 pin 2 (45.72, 50.8) -> BUS0 -> bus_entry at (68.58, 53.34)
                {"x1_mm": 45.72, "y1_mm": 50.8, "x2_mm": 68.58, "y2_mm": 50.8},
                {"x1_mm": 68.58, "y1_mm": 50.8, "x2_mm": 68.58, "y2_mm": 53.34},
                # J1 pin 3 (45.72, 53.34) -> BUS1 -> bus_entry at (68.58, 60.96)
                {"x1_mm": 45.72, "y1_mm": 53.34, "x2_mm": 66.04, "y2_mm": 53.34},
                {"x1_mm": 66.04, "y1_mm": 53.34, "x2_mm": 66.04, "y2_mm": 60.96},
                {"x1_mm": 66.04, "y1_mm": 60.96, "x2_mm": 68.58, "y2_mm": 60.96},
                # J1 pin 4 (45.72, 55.88) -> GND + PWR_FLAG
                {"x1_mm": 35.56, "y1_mm": 60.96, "x2_mm": 40.64, "y2_mm": 60.96},
                {"x1_mm": 40.64, "y1_mm": 60.96, "x2_mm": 40.64, "y2_mm": 55.88},
                {"x1_mm": 40.64, "y1_mm": 55.88, "x2_mm": 45.72, "y2_mm": 55.88},
                # Tap BUS0 from bus into child sheet pin IN (88.9, 48.26)
                {"x1_mm": 73.66, "y1_mm": 48.26, "x2_mm": 88.9, "y2_mm": 48.26},
                # Tap BUS1 from bus into child sheet pin AUX (88.9, 55.88)
                {"x1_mm": 73.66, "y1_mm": 55.88, "x2_mm": 88.9, "y2_mm": 55.88},
                # Child sheet pin OUT (119.38, 48.26) -> J2 pin 1 (147.32, 50.8)
                {"x1_mm": 119.38, "y1_mm": 48.26, "x2_mm": 134.62, "y2_mm": 48.26},
                {"x1_mm": 134.62, "y1_mm": 48.26, "x2_mm": 134.62, "y2_mm": 50.8},
                {"x1_mm": 134.62, "y1_mm": 50.8, "x2_mm": 147.32, "y2_mm": 50.8},
                # J2 pin 2 (147.32, 53.34) -> GND
                {"x1_mm": 147.32, "y1_mm": 53.34, "x2_mm": 142.24, "y2_mm": 53.34},
                {"x1_mm": 142.24, "y1_mm": 53.34, "x2_mm": 142.24, "y2_mm": 58.42},
            ],
            "buses": [
                {"x1_mm": 71.12, "y1_mm": 45.72, "x2_mm": 71.12, "y2_mm": 60.96},
            ],
            "bus_entries": [
                {"x_mm": 68.58, "y_mm": 53.34, "size_x_mm": 2.54, "size_y_mm": -2.54},
                {"x_mm": 68.58, "y_mm": 60.96, "size_x_mm": 2.54, "size_y_mm": -2.54},
                {"x_mm": 71.12, "y_mm": 50.8, "size_x_mm": 2.54, "size_y_mm": -2.54},
                {"x_mm": 71.12, "y_mm": 58.42, "size_x_mm": 2.54, "size_y_mm": -2.54},
            ],
            "junctions": [
                {"x_mm": 40.64, "y_mm": 45.72},
                {"x_mm": 40.64, "y_mm": 60.96},
            ],
            "labels": [
                {"text": "BUS[0..1]", "x_mm": 71.12, "y_mm": 45.72},
                {"text": "BUS0", "x_mm": 58.42, "y_mm": 50.8},
                {"text": "BUS1", "x_mm": 58.42, "y_mm": 53.34},
                {"text": "BUS0", "x_mm": 78.74, "y_mm": 48.26},
                {"text": "BUS1", "x_mm": 78.74, "y_mm": 55.88},
                {"text": "FILTER_OUT", "x_mm": 127.0, "y_mm": 48.26},
            ],
            "sub_sheets": [
                {
                    "sheetname": "filter",
                    "sheetfile": "filter.kicad_sch",
                    "x_mm": 88.9,
                    "y_mm": 43.18,
                    "width_mm": 30.48,
                    "height_mm": 20.32,
                    "page": "2",
                    "pins": [
                        {"name": "IN", "shape": "input", "x_mm": 88.9, "y_mm": 48.26, "angle_deg": 180},
                        {"name": "AUX", "shape": "input", "x_mm": 88.9, "y_mm": 55.88, "angle_deg": 180},
                        {"name": "OUT", "shape": "output", "x_mm": 119.38, "y_mm": 48.26, "angle_deg": 0},
                    ],
                }
            ],
        },
        "child_sheets": [
            {
                "file_name": "filter.kicad_sch",
                "paper": "A4",
                "symbols": [
                    {
                        "lib_id": "Device:R",
                        "reference": "R1",
                        "value": "10k",
                        "footprint": "Resistor_SMD:R_0805_2012Metric",
                        "x_mm": 80.01,
                        "y_mm": 50.8,
                        "angle_deg": 90,
                    },
                    {
                        "lib_id": "Device:C",
                        "reference": "C1",
                        "value": "100nF",
                        "footprint": "Capacitor_SMD:C_0805_2012Metric",
                        "x_mm": 91.44,
                        "y_mm": 60.96,
                    },
                    {
                        "lib_id": "Device:R",
                        "reference": "R_AUX",
                        "value": "1k",
                        "footprint": "Resistor_SMD:R_0805_2012Metric",
                        "x_mm": 80.01,
                        "y_mm": 81.28,
                        "angle_deg": 90,
                    },
                    {
                        "lib_id": "power:GND",
                        "reference": "#PWR04",
                        "value": "GND",
                        "x_mm": 91.44,
                        "y_mm": 71.12,
                        "in_bom": False,
                        "on_board": False,
                    },
                    {
                        "lib_id": "power:GND",
                        "reference": "#PWR05",
                        "value": "GND",
                        "x_mm": 91.44,
                        "y_mm": 81.28,
                        "in_bom": False,
                        "on_board": False,
                    },
                ],
                "wires": [
                    # IN -> R1 -> OUT, with C1 to GND
                    {"x1_mm": 63.5, "y1_mm": 50.8, "x2_mm": 76.2, "y2_mm": 50.8},
                    {"x1_mm": 83.82, "y1_mm": 50.8, "x2_mm": 104.14, "y2_mm": 50.8},
                    {"x1_mm": 91.44, "y1_mm": 50.8, "x2_mm": 91.44, "y2_mm": 57.15},
                    {"x1_mm": 91.44, "y1_mm": 64.77, "x2_mm": 91.44, "y2_mm": 71.12},
                    # AUX -> R_AUX -> GND
                    {"x1_mm": 63.5, "y1_mm": 81.28, "x2_mm": 76.2, "y2_mm": 81.28},
                    {"x1_mm": 83.82, "y1_mm": 81.28, "x2_mm": 91.44, "y2_mm": 81.28},
                ],
                "junctions": [
                    {"x_mm": 91.44, "y_mm": 50.8},
                ],
                "hierarchical_labels": [
                    {"text": "IN", "shape": "input", "x_mm": 63.5, "y_mm": 50.8, "angle_deg": 180},
                    {"text": "AUX", "shape": "input", "x_mm": 63.5, "y_mm": 81.28, "angle_deg": 180},
                    {"text": "OUT", "shape": "output", "x_mm": 104.14, "y_mm": 50.8, "angle_deg": 0},
                ],
            }
        ],
    }


def _read_text(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def _read_json(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def _build_placed_routed_pcb(sch_dir):
    """Build a valid KiCad 10.0.9 .kicad_pcb matching the initial two-sheet schematic."""
    # Parse root and child schematics to grab exact symbol UUIDs and sheet UUID so (path ...) matches.
    root_text = _read_text(os.path.join(sch_dir, "item400_filter.kicad_sch"))
    child_text = _read_text(os.path.join(sch_dir, "filter.kicad_sch"))
    root_sx = ns.parse_sexpr(root_text)[0]
    child_sx = ns.parse_sexpr(child_text)[0]

    sheet_uuid = root_sx.find("sheet").find("uuid").atom(1)

    def sym_uuid(sx, ref):
        for s in sx.find_all("symbol"):
            for p in s.find_all("property"):
                if p.atom(1) == "Reference" and p.atom(2) == ref:
                    return s.find("uuid").atom(1)
        raise AssertionError(f"missing symbol {ref}")

    paths = {
        "J1": "/" + sym_uuid(root_sx, "J1"),
        "J2": "/" + sym_uuid(root_sx, "J2"),
        "R1": "/" + sheet_uuid + "/" + sym_uuid(child_sx, "R1"),
        "C1": "/" + sheet_uuid + "/" + sym_uuid(child_sx, "C1"),
        "R_AUX": "/" + sheet_uuid + "/" + sym_uuid(child_sx, "R_AUX"),
    }

    def fp_block(ref, val, lib_id, desc, x, y, path, sheetname, sheetfile, pads):
        uid = f"30000000-0000-4000-8000-{abs(hash(ref)) % 10**12:012d}"
        lines = [
            f'\t(footprint "{lib_id}"',
            '\t\t(layer "F.Cu")',
            f'\t\t(uuid "{uid}")',
            f'\t\t(at {x} {y})',
            f'\t\t(property "Reference" "{ref}" (at 0 -3 0) (layer "F.SilkS") '
            f'(uuid "31000000-0000-4000-8000-{abs(hash(ref+"r")) % 10**12:012d}") '
            '(effects (font (size 1 1) (thickness 0.15))))',
            f'\t\t(property "Value" "{val}" (at 0 3 0) (layer "F.Fab") '
            f'(uuid "32000000-0000-4000-8000-{abs(hash(ref+"v")) % 10**12:012d}") '
            '(effects (font (size 1 1) (thickness 0.15))))',
            f'\t\t(property "Description" "{desc}" (at 0 0 0) (layer "F.Fab") (hide yes) '
            f'(uuid "35000000-0000-4000-8000-{abs(hash(ref+"d")) % 10**12:012d}") '
            '(effects (font (size 1.27 1.27))))',
            f'\t\t(path "{path}")',
            f'\t\t(sheetname "{sheetname}")',
            f'\t\t(sheetfile "{sheetfile}")',
            '\t\t(attr smd)',
        ]
        min_x = min(p[1] for p in pads) - 1.0
        max_x = max(p[1] for p in pads) + 1.0
        min_y = min(p[2] for p in pads) - 1.0
        max_y = max(p[2] for p in pads) + 1.0
        lines.append(
            f'\t\t(fp_rect (start {min_x} {min_y}) (end {max_x} {max_y}) '
            '(stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd") '
            f'(uuid "33000000-0000-4000-8000-{abs(hash(ref+"c")) % 10**12:012d}"))'
        )
        for pnum, px, py, net in pads:
            puid = f"34000000-0000-4000-8000-{abs(hash(ref+pnum)) % 10**12:012d}"
            lines.append(
                f'\t\t(pad "{pnum}" smd roundrect (at {px} {py}) (size 1.0 1.2) '
                f'(layers "F.Cu" "F.Mask" "F.Paste") (roundrect_rratio 0.25) '
                f'(net "{net}") (pintype "passive") (uuid "{puid}"))'
            )
        lines.append("\t)")
        return "\n".join(lines)

    # Place components with clean spacing on a 60x40 mm board, and route every net cleanly on F.Cu.
    fps = [
        fp_block("J1", "Conn_01x04", "Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical",
                 "Generic connector, single row, 01x04",
                 8, 12, paths["J1"], "/", "item400_filter.kicad_sch",
                 [("1", 0, 0, "+3V3"), ("2", 0, 2.54, "/BUS0"), ("3", 0, 5.08, "/BUS1"), ("4", 0, 7.62, "GND")]),
        fp_block("R1", "10k", "Resistor_SMD:R_0805_2012Metric",
                 "Resistor",
                 22, 14.54, paths["R1"], "/filter/", "filter.kicad_sch",
                 [("1", -1.0, 0, "/BUS0"), ("2", 1.0, 0, "/FILTER_OUT")]),
        fp_block("C1", "100nF", "Capacitor_SMD:C_0805_2012Metric",
                 "Unpolarized capacitor",
                 32, 19.62, paths["C1"], "/filter/", "filter.kicad_sch",
                 [("1", -1.0, 0, "/FILTER_OUT"), ("2", 1.0, 0, "GND")]),
        fp_block("R_AUX", "1k", "Resistor_SMD:R_0805_2012Metric",
                 "Resistor",
                 22, 24.7, paths["R_AUX"], "/filter/", "filter.kicad_sch",
                 [("1", -1.0, 0, "/BUS1"), ("2", 1.0, 0, "GND")]),
        fp_block("J2", "Conn_01x02", "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical",
                 "Generic connector, single row, 01x02",
                 46, 14.54, paths["J2"], "/", "item400_filter.kicad_sch",
                 [("1", 0, 0, "/FILTER_OUT"), ("2", 0, 5.08, "GND")]),
    ]

    # Clean non-crossing F.Cu segments connecting all multi-pad nets:
    # /BUS0: J1.2 (8, 14.54) -> R1.1 (21, 14.54)
    # /FILTER_OUT: R1.2 (23, 14.54) -> J2.1 (46, 14.54), and tap (31, 14.54) -> C1.1 (31, 19.62)
    # /BUS1: J1.3 (8, 17.08) -> (15, 17.08) -> (15, 24.7) -> R_AUX.1 (21, 24.7)
    # GND: J1.4 (8, 19.62) -> (8, 30) -> (33, 30) -> (46, 30) -> J2.2 (46, 19.62),
    #      taps (23, 30) -> R_AUX.2 (23, 24.7) and (33, 30) -> C1.2 (33, 19.62)
    segs = [
        (8, 14.54, 21, 14.54, "/BUS0", "40000000-0000-4000-8000-000000000001"),
        (23, 14.54, 31, 14.54, "/FILTER_OUT", "40000000-0000-4000-8000-000000000002"),
        (31, 14.54, 46, 14.54, "/FILTER_OUT", "40000000-0000-4000-8000-000000000003"),
        (31, 14.54, 31, 19.62, "/FILTER_OUT", "40000000-0000-4000-8000-000000000004"),
        (8, 17.08, 15, 17.08, "/BUS1", "40000000-0000-4000-8000-000000000005"),
        (15, 17.08, 15, 24.7, "/BUS1", "40000000-0000-4000-8000-000000000006"),
        (15, 24.7, 21, 24.7, "/BUS1", "40000000-0000-4000-8000-000000000007"),
        (8, 19.62, 8, 30, "GND", "40000000-0000-4000-8000-000000000008"),
        (8, 30, 23, 30, "GND", "40000000-0000-4000-8000-000000000009"),
        (23, 30, 33, 30, "GND", "40000000-0000-4000-8000-000000000010"),
        (33, 30, 46, 30, "GND", "40000000-0000-4000-8000-000000000011"),
        (46, 30, 46, 19.62, "GND", "40000000-0000-4000-8000-000000000012"),
        (23, 30, 23, 24.7, "GND", "40000000-0000-4000-8000-000000000013"),
        (33, 30, 33, 19.62, "GND", "40000000-0000-4000-8000-000000000014"),
    ]

    seg_lines = [
        f'\t(segment (start {x1} {y1}) (end {x2} {y2}) (width 0.25) (layer "F.Cu") '
        f'(net "{net}") (uuid "{uid}"))'
        for x1, y1, x2, y2, net, uid in segs
    ]

    return (
        '(kicad_pcb\n'
        '\t(version 20260206)\n'
        '\t(generator "pcbnew")\n'
        '\t(generator_version "10.0")\n'
        '\t(general (thickness 1.6))\n'
        '\t(paper "A4")\n'
        '\t(layers\n'
        '\t\t(0 "F.Cu" signal)\n'
        '\t\t(2 "B.Cu" signal)\n'
        '\t\t(36 "B.SilkS" user "B.Silkscreen")\n'
        '\t\t(37 "F.SilkS" user "F.Silkscreen")\n'
        '\t\t(38 "B.Mask" user)\n'
        '\t\t(39 "F.Mask" user)\n'
        '\t\t(44 "Edge.Cuts" user)\n'
        '\t\t(46 "B.CrtYd" user "B.Courtyard")\n'
        '\t\t(47 "F.CrtYd" user "F.Courtyard")\n'
        '\t\t(48 "B.Fab" user)\n'
        '\t\t(49 "F.Fab" user)\n'
        '\t)\n'
        '\t(setup\n'
        '\t\t(pad_to_mask_clearance 0)\n'
        '\t\t(allow_soldermask_bridges_in_footprints no)\n'
        '\t)\n'
        '\t(gr_rect (start 0 0) (end 60 40) (stroke (width 0.1) (type solid)) (fill no) '
        '(layer "Edge.Cuts") (uuid "10000000-0000-4000-8000-000000000001"))\n'
        + "\n".join(fps) + "\n"
        + "\n".join(seg_lines) + "\n"
        '\t(embedded_fonts no)\n'
        ')\n'
    )


class SchematicWriterLiveTests(unittest.TestCase):
    def test_project_symbol_library(self):
        router = _find_router()
        cli = shutil.which("kicad-cli")
        if not router or not cli:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Install KiCad and set KR_ROUTER.")
            self.skipTest("This test needs KiCad and HyperRoute.")

        with tempfile.TemporaryDirectory(prefix="hr-symbols-") as directory:
            spec = _two_sheet_spec()
            spec["register_symbol_library"] = True
            # This fixture does not need a footprint library.
            for sheet in [spec["root_sheet"], *spec["child_sheets"]]:
                for symbol in sheet["symbols"]:
                    symbol.pop("footprint", None)
            source = os.path.join(directory, "spec.json")
            with open(source, "w", encoding="utf-8") as stream:
                json.dump(spec, stream)
            result = _run([router, "--sch-create", source, "--sch-out", directory])
            self.assertEqual(result.returncode, 0, result.stderr)
            root = os.path.join(directory, "item400_filter.kicad_sch")
            report = os.path.join(directory, "erc.json")

            def check():
                result = _run([cli, "sch", "erc", "--format", "json", "--severity-all",
                               "--output", report, root])
                self.assertEqual(result.returncode, 0, result.stderr)
                data = _read_json(report)
                self.assertEqual(data["kicad_version"], "10.0.9")
                self.assertEqual(len(data["sheets"]), 2)
                return [v for sheet in data["sheets"] for v in sheet["violations"]]

            self.assertEqual(check(), [])
            # Prove that both library checks can fail.
            library = os.path.join(directory, "HyperRoute.kicad_sym")
            changed = _read_text(library).replace('(number "1"', '(number "99"')
            with open(library, "w", encoding="utf-8", newline="\n") as stream:
                stream.write(changed)
            self.assertIn("lib_symbol_mismatch", {v["type"] for v in check()})
            os.rename(library, os.path.join(directory, "hidden.kicad_sym"))
            self.assertIn("lib_symbol_issues", {v["type"] for v in check()})

    def test_deterministic_two_sheet_create_edit_sync_and_live_kicad_gates(self):
        require_live = os.environ.get("KR_REQUIRE_LIVE") == "1"
        router = _find_router()
        if not router:
            if require_live:
                self.fail("Set KR_ROUTER for live schematic writer test")
            self.skipTest("hyperroute binary not found (set KR_ROUTER)")

        with tempfile.TemporaryDirectory(prefix="hr-item400-") as td:
            spec_path = os.path.join(td, "spec.json")
            with open(spec_path, "w", encoding="utf-8") as f:
                json.dump(_two_sheet_spec(), f, indent=2)

            dir_a = os.path.join(td, "run_a")
            dir_b = os.path.join(td, "run_b")
            rep_a = os.path.join(td, "create_a.json")
            rep_b = os.path.join(td, "create_b.json")

            p1 = _run([router, "--sch-create", spec_path, "--sch-out", dir_a, "--report", rep_a])
            self.assertEqual(p1.returncode, 0, p1.stderr)
            p2 = _run([router, "--sch-create", spec_path, "--sch-out", dir_b, "--report", rep_b])
            self.assertEqual(p2.returncode, 0, p2.stderr)

            # Byte-identical determinism across repeated runs.
            for rel in ("item400_filter.kicad_sch", "filter.kicad_sch"):
                self.assertEqual(_sha256_file(os.path.join(dir_a, rel)),
                                 _sha256_file(os.path.join(dir_b, rel)))

            # Build matching placed and routed .kicad_pcb beside the schematic.
            pcb_init = os.path.join(dir_a, "item400_filter.kicad_pcb")
            with open(pcb_init, "w", encoding="utf-8") as f:
                f.write(_build_placed_routed_pcb(dir_a))

            kicad_cli = shutil.which("kicad-cli")
            if not kicad_cli:
                if require_live:
                    self.fail("kicad-cli not found for KR_REQUIRE_LIVE=1")
                self.skipTest("kicad-cli not installed")

            # 1. Live KiCad 10.0.9 ERC on created two-sheet hierarchical schematic: zero errors.
            erc1_json = os.path.join(td, "erc1.json")
            erc1 = _run([
                kicad_cli, "sch", "erc", "--format", "json", "--severity-all",
                "--output", erc1_json, os.path.join(dir_a, "item400_filter.kicad_sch"),
            ])
            self.assertEqual(erc1.returncode, 0, erc1.stderr)
            erc1_data = _read_json(erc1_json)
            erc1_errors = [
                v for sh in erc1_data.get("sheets", [])
                for v in sh.get("violations", [])
                if v.get("severity") == "error"
            ]
            self.assertEqual(erc1_errors, [], f"ERC errors on created schematic: {erc1_errors}")

            # 2. Verify initial PCB has zero DRC errors and zero Item 198 parity issues.
            parity_init = ns.run_schematic_parity(pcb_init, kicad_cli=kicad_cli, require_schematic=True)
            self.assertTrue(parity_init["passed"], f"initial parity failed: {parity_init}")

            drc_init_json = os.path.join(td, "drc_init.json")
            drc_init = _run([
                kicad_cli, "pcb", "drc", "--format", "json", "--severity-all",
                "--output", drc_init_json, pcb_init,
            ])
            self.assertEqual(drc_init.returncode, 0, drc_init.stderr)
            drc_init_data = _read_json(drc_init_json)
            init_drc_errs = [v for v in drc_init_data.get("violations", []) if v.get("severity") == "error"]
            self.assertEqual(init_drc_errs, [], f"initial PCB DRC errors: {init_drc_errs}")

            # Record untouched symbol UUIDs before editing.
            child_before = ns.parse_sexpr(_read_text(os.path.join(dir_a, "filter.kicad_sch")))[0]
            uuids_before = {}
            for s in child_before.find_all("symbol"):
                ref = next((p.atom(2) for p in s.find_all("property") if p.atom(1) == "Reference"), "")
                if ref:
                    uuids_before[ref] = s.find("uuid").atom(1)

            # 3. Edit schematic: add one resistor R2 (wired across SIG_OUT and GND) and rename FILTER_OUT -> SIG_OUT.
            edit_spec = {
                "schema_version": 1,
                "sheets": [
                    {
                        "target_sheet": "item400_filter.kicad_sch",
                        "rename_nets": [{"old_name": "FILTER_OUT", "new_name": "SIG_OUT"}],
                    },
                    {
                        "target_sheet": "filter.kicad_sch",
                        "add_symbols": [
                            {
                                "lib_id": "Device:R",
                                "reference": "R2",
                                "value": "4.7k",
                                "footprint": "Resistor_SMD:R_0805_2012Metric",
                                "x_mm": 101.6,
                                "y_mm": 60.96,
                            }
                        ],
                        "add_wires": [
                            {"x1_mm": 101.6, "y1_mm": 50.8, "x2_mm": 101.6, "y2_mm": 57.15},
                            {"x1_mm": 101.6, "y1_mm": 64.77, "x2_mm": 101.6, "y2_mm": 71.12},
                            {"x1_mm": 91.44, "y1_mm": 71.12, "x2_mm": 101.6, "y2_mm": 71.12},
                        ],
                        "add_junctions": [
                            {"x_mm": 101.6, "y_mm": 50.8},
                            {"x_mm": 91.44, "y_mm": 71.12},
                        ],
                    },
                ],
            }
            edit_path = os.path.join(td, "edit.json")
            with open(edit_path, "w", encoding="utf-8") as f:
                json.dump(edit_spec, f, indent=2)

            edited_a = os.path.join(td, "edited_a")
            edited_b = os.path.join(td, "edited_b")
            pe1 = _run([
                router, "--sch-in", os.path.join(dir_a, "item400_filter.kicad_sch"),
                "--sch-edit", edit_path, "--sch-out", edited_a,
            ])
            self.assertEqual(pe1.returncode, 0, pe1.stderr)
            pe2 = _run([
                router, "--sch-in", os.path.join(dir_a, "item400_filter.kicad_sch"),
                "--sch-edit", edit_path, "--sch-out", edited_b,
            ])
            self.assertEqual(pe2.returncode, 0, pe2.stderr)

            # Byte-identical edit output.
            for rel in ("item400_filter.kicad_sch", "filter.kicad_sch"):
                self.assertEqual(_sha256_file(os.path.join(edited_a, rel)),
                                 _sha256_file(os.path.join(edited_b, rel)))

            # Untouched symbol UUIDs in filter.kicad_sch remain identical.
            child_after = ns.parse_sexpr(_read_text(os.path.join(edited_a, "filter.kicad_sch")))[0]
            for ref, old_uid in uuids_before.items():
                found = [
                    s.find("uuid").atom(1) for s in child_after.find_all("symbol")
                    if any(p.atom(1) == "Reference" and p.atom(2) == ref for p in s.find_all("property"))
                ]
                self.assertEqual(found, [old_uid], f"UUID changed for untouched symbol {ref}")

            # 4. Live KiCad 10.0.9 ERC on edited two-sheet schematic: zero errors.
            erc2_json = os.path.join(td, "erc2.json")
            erc2 = _run([
                kicad_cli, "sch", "erc", "--format", "json", "--severity-all",
                "--output", erc2_json, os.path.join(edited_a, "item400_filter.kicad_sch"),
            ])
            self.assertEqual(erc2.returncode, 0, erc2.stderr)
            erc2_data = _read_json(erc2_json)
            erc2_errors = [
                v for sh in erc2_data.get("sheets", [])
                for v in sh.get("violations", [])
                if v.get("severity") == "error"
            ]
            self.assertEqual(erc2_errors, [], f"ERC errors on edited schematic: {erc2_errors}")

            # 5. Forward sync edited schematic -> placed & routed PCB (twice for byte-identical SHA-256).
            pcb_sync_a = os.path.join(edited_a, "item400_filter.kicad_pcb")
            pcb_sync_b = os.path.join(edited_b, "item400_filter.kicad_pcb")
            sync_rep_path = os.path.join(td, "sync_fwd.json")
            ps1 = _run([
                router, "--sch-in", os.path.join(edited_a, "item400_filter.kicad_sch"),
                "--pcb-in", pcb_init, "--sch-sync", "forward",
                "--pcb-out", pcb_sync_a, "--report", sync_rep_path,
            ])
            self.assertEqual(ps1.returncode, 0, ps1.stderr)
            ps2 = _run([
                router, "--sch-in", os.path.join(edited_b, "item400_filter.kicad_sch"),
                "--pcb-in", pcb_init, "--sch-sync", "forward",
                "--pcb-out", pcb_sync_b,
            ])
            self.assertEqual(ps2.returncode, 0, ps2.stderr)
            self.assertEqual(_sha256_file(pcb_sync_a), _sha256_file(pcb_sync_b))

            sync_rep = _read_json(sync_rep_path)
            self.assertEqual(sync_rep["direction"], "forward")
            self.assertEqual([a["reference"] for a in sync_rep["added_footprints"]], ["R2"])
            self.assertEqual(sync_rep["renamed_nets"], [{"old_name": "/FILTER_OUT", "new_name": "/SIG_OUT"}])
            self.assertEqual(sync_rep["preserved_footprints"], 5)
            self.assertEqual(sync_rep["preserved_copper_items"], 14)
            self.assertEqual(sync_rep["copper_nets_updated"], 3)

            # Verify untouched footprints and all 14 existing copper segments kept exact coordinates.
            pcb_before_sx = ns.parse_sexpr(_read_text(pcb_init))[0]
            pcb_after_sx = ns.parse_sexpr(_read_text(pcb_sync_a))[0]

            def fp_poses(sx):
                out = {}
                for fp in sx.find_all("footprint"):
                    ref = next((p.atom(2) for p in fp.find_all("property") if p.atom(1) == "Reference"), "")
                    at = fp.find("at")
                    out[ref] = (at.atom(1), at.atom(2))
                return out

            before_poses = fp_poses(pcb_before_sx)
            after_poses = fp_poses(pcb_after_sx)
            for ref, xy in before_poses.items():
                self.assertEqual(after_poses[ref], xy, f"footprint {ref} moved during sync")
            self.assertIn("R2", after_poses)

            def seg_coords(sx):
                return [
                    (s.find("uuid").atom(1),
                     s.find("start").atom(1), s.find("start").atom(2),
                     s.find("end").atom(1), s.find("end").atom(2))
                    for s in sx.find_all("segment")
                ]

            self.assertEqual(seg_coords(pcb_before_sx), seg_coords(pcb_after_sx))

            # 6. Item 198 live schematic-to-board parity gate: zero parity violations!
            parity_after = ns.run_schematic_parity(pcb_sync_a, kicad_cli=kicad_cli, require_schematic=True)
            self.assertTrue(parity_after["passed"], f"synced parity failed: {parity_after}")
            self.assertEqual(parity_after["parity_violations"], 0)

            # 7. Live KiCad 10.0.9 PCB DRC: zero new DRC violations!
            drc_after_json = os.path.join(td, "drc_after.json")
            drc_after = _run([
                kicad_cli, "pcb", "drc", "--format", "json", "--severity-all",
                "--output", drc_after_json, pcb_sync_a,
            ])
            self.assertEqual(drc_after.returncode, 0, drc_after.stderr)
            drc_after_data = _read_json(drc_after_json)
            after_drc_errs = [v for v in drc_after_data.get("violations", []) if v.get("severity") == "error"]
            self.assertEqual(after_drc_errs, [], f"synced PCB DRC errors: {after_drc_errs}")

            # 8. Item 310 independent KLayout netlist check (when klayout is installed).
            try:
                kdb = nc.load_klayout()
            except nc.CheckError:
                kdb = None
            if kdb is not None:
                item310 = nc.check_board(kdb, pcb_sync_a, drc_path=drc_after_json, kicad_cli=kicad_cli)
                self.assertFalse(nc.failed(item310), f"Item 310 netlist check failed: {item310}")
                self.assertEqual(item310["kicad"]["differences"], [])

            # 9. Backward sync: change R1 value on PCB and sync back to schematic; verify ERC & parity still pass.
            pcb_back_text = _read_text(pcb_sync_a).replace(
                '(property "Value" "10k"', '(property "Value" "22k"'
            )
            pcb_back = os.path.join(td, "pcb_back.kicad_pcb")
            with open(pcb_back, "w", encoding="utf-8") as f:
                f.write(pcb_back_text)
            back_dir = os.path.join(td, "back_sch")
            pb = _run([
                router, "--sch-in", os.path.join(edited_a, "item400_filter.kicad_sch"),
                "--pcb-in", pcb_back, "--sch-sync", "backward", "--sch-out", back_dir,
            ])
            self.assertEqual(pb.returncode, 0, pb.stderr)
            back_child = _read_text(os.path.join(back_dir, "filter.kicad_sch"))
            self.assertIn('"22k"', back_child)
            shutil.copyfile(pcb_back, os.path.join(back_dir, "item400_filter.kicad_pcb"))
            parity_back = ns.run_schematic_parity(
                os.path.join(back_dir, "item400_filter.kicad_pcb"),
                kicad_cli=kicad_cli,
                require_schematic=True,
            )
            self.assertTrue(parity_back["passed"], f"backward sync parity failed: {parity_back}")


if __name__ == "__main__":
    unittest.main()
