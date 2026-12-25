# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and live KiCad 10.0.9 tests for tools/design_query_mcp.py (plan item 409)."""
import hashlib
import io
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from unittest import mock

TOOLS_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "tools"))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import design_query_mcp as dq  # noqa: E402
import review_record as rr  # noqa: E402

SCRIPT_PATH = os.path.join(TOOLS_DIR, "design_query_mcp.py")


def _find_demo_root():
    for cand in (
        "/usr/share/kicad/demos",
        "/usr/local/share/kicad/demos",
        "C:/Program Files/KiCad/10.0/share/kicad/demos",
    ):
        if os.path.isdir(cand):
            return cand
    return None


def _has_kicad_cli():
    return shutil.which("kicad-cli") is not None


def _snapshot_tree(root):
    snap = {}
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        for fname in sorted(filenames):
            full = os.path.join(dirpath, fname)
            rel = os.path.relpath(full, root).replace("\\", "/")
            with open(full, "rb") as f:
                snap[rel] = hashlib.sha256(f.read()).hexdigest()
    return snap


# ---------------------------------------------------------------------------
# Synthetic KiCad 10 fixtures
# ---------------------------------------------------------------------------

SYNTHETIC_PCB = """(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (4 "In1.Cu" power)
    (6 "In2.Cu" signal)
    (2 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (setup
    (stackup
      (layer "F.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 1" (type "core") (thickness 0.2) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
      (layer "In1.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 2" (type "core") (thickness 1.06) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
      (layer "In2.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 3" (type "core") (thickness 0.2) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
      (layer "B.Cu" (type "copper") (thickness 0.035))
      (copper_finish "ENIG")
    )
  )
  (net 0 "")
  (net 1 "GND")
  (net 2 "/Power/VCC_3V3")
  (net 3 "/SubA/DATA")
  (net 4 "/SubB/DATA")
  (net 5 "/SubA/CLK")

  (gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts"))
  (gr_rect (start 50 5) (end 70 25) (layer "Edge.Cuts"))
  (gr_rect (start 10 10) (end 20 20) (layer "Edge.Cuts"))

  (footprint "Package_SO:SOIC-8" (layer "F.Cu") (at 10 5 0) (uuid "fp-u1")
    (property "Reference" "U1")
    (property "Value" "MCU|Bad`<script>`")
    (pad "1" smd rect (at -2 0) (size 1 1) (layers "F.Cu" "F.Mask") (net 2 "/Power/VCC_3V3") (uuid "p-u1-1"))
    (pad "2" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net 1 "GND") (uuid "p-u1-2"))
    (pad "3" smd rect (at 2 0) (size 1 1) (layers "F.Cu" "F.Mask") (net 5 "/SubA/CLK") (uuid "p-u1-3"))
  )
  (footprint "Resistor_SMD:R_0603" (layer "B.Cu") (at 25 5 90) (uuid "fp-r1")
    (property "Reference" "R1")
    (property "Value" "10k")
    (pad "1" thru_hole circle (at -1 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu" "*.Mask") (net 5 "/SubA/CLK") (uuid "p-r1-1"))
    (pad "2" thru_hole circle (at 1 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu" "*.Mask") (net 1 "GND") (uuid "p-r1-2"))
  )
  (footprint "NetTie:NetTie-2" (layer "F.Cu") (at 35 25 0) (uuid "fp-nt1")
    (property "Reference" "NT1")
    (property "Value" "NetTie")
    (net_tie_pad_groups "1,2")
    (pad "1" smd rect (at -0.5 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "GND") (uuid "p-nt1-1"))
    (pad "2" smd rect (at 0.5 0) (size 0.5 0.5) (layers "F.Cu") (net 3 "/SubA/DATA") (uuid "p-nt1-2"))
  )

  (segment (start 12 5) (end 24 5) (width 0.25) (layer "F.Cu") (net 5))
  (arc (start 24 5) (mid 25 6) (end 26 5) (width 0.25) (layer "F.Cu") (net 5))
  (via (at 18 5) (size 0.6) (drill 0.3) (layers "F.Cu" "In1.Cu") (net 5))
  (via (at 10 8) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))

  (zone (net 1) (net_name "GND") (layer "In1.Cu") (name "GND_PLANE") (uuid "z-gnd") (priority 1)
    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
    (filled_polygon (layer "In1.Cu")
      (pts (xy 2 22) (xy 38 22) (xy 38 28) (xy 2 28)))
  )
  (zone (net 2) (net_name "/Power/VCC_3V3") (layers "F.Cu" "B.Cu") (name "VCC_POUR") (uuid "z-vcc") (priority 0)
    (polygon (pts (xy 52 7) (xy 68 7) (xy 68 23) (xy 52 23)))
    (filled_polygon (layer "F.Cu")
      (pts (xy 53 8) (xy 67 8) (xy 67 22) (xy 53 22)))
  )
)
"""

STALE_ZONE_EXTRA = """
  (segment (start 10 25) (end 20 25) (width 0.3) (layer "In1.Cu") (net 2))
"""

SYNTHETIC_DRU = """(version 1)
(rule "waived_silk"
  (constraint silk_clearance (min 0.1mm))
  (severity ignore)
)
(rule "hv_gap"
  (constraint clearance (min 0.5mm))
)
"""

SYNTHETIC_NETLIST = """(export
  (version "E")
  (design
    (source "/tmp/synthetic/demo.kicad_sch")
    (date "2026-12-25T12:00:00")
    (tool "Eeschema 10.0.9")
    (sheet (number "1") (name "/") (title_block (source "demo.kicad_sch")))
    (sheet (number "2") (name "/SubA/") (title_block (source "sub_a.kicad_sch")))
  )
  (components
    (comp (ref "U1") (value "MCU") (footprint "Package_SO:SOIC-8")
      (libsource (lib "MCU") (part "MCU_8"))
      (property (name "Sheetfile") (value "demo.kicad_sch"))
      (sheetpath (names "/") (tstamps "/"))
    )
    (comp (ref "R1") (value "10k") (footprint "Resistor_SMD:R_0603")
      (libsource (lib "Device") (part "R"))
      (property (name "Sheetfile") (value "sub_a.kicad_sch"))
      (sheetpath (names "/SubA/") (tstamps "/sub-a/"))
    )
  )
  (nets
    (net (code "1") (name "GND") (class "Default")
      (node (ref "U1") (pin "2") (pinfunction "VSS") (pintype "power_in"))
      (node (ref "R1") (pin "2") (pintype "passive"))
    )
    (net (code "2") (name "/Power/VCC_3V3") (class "Power")
      (node (ref "U1") (pin "1") (pinfunction "VDD") (pintype "power_in"))
    )
    (net (code "3") (name "/SubA/CLK") (class "Default")
      (node (ref "U1") (pin "3") (pinfunction "SCLK") (pintype "output"))
      (node (ref "R1") (pin "1") (pintype "passive"))
    )
    (net (code "4") (name "/SubA/DATA") (class "Default")
      (node (ref "U1") (pin "4") (pinfunction "SDA") (pintype "bidirectional"))
    )
    (net (code "5") (name "/SubB/DATA") (class "Default")
      (node (ref "U1") (pin "5") (pinfunction "SDB") (pintype "bidirectional"))
    )
  )
)
"""


def _write_synthetic_project(folder, *, stale_zone=False, with_schematic=True, with_subsheet=True,
                             subsheet_version=20260306, outside_subsheet=False):
    pcb_text = SYNTHETIC_PCB
    if stale_zone:
        pcb_text = pcb_text.rstrip()[:-1] + STALE_ZONE_EXTRA + ")\n"
    pcb_path = os.path.join(folder, "demo.kicad_pcb")
    with open(pcb_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(pcb_text)
    with open(os.path.join(folder, "demo.kicad_dru"), "w", encoding="utf-8", newline="\n") as f:
        f.write(SYNTHETIC_DRU)
    with open(os.path.join(folder, "demo.kicad_pro"), "w", encoding="utf-8", newline="\n") as f:
        json.dump({"board": {"design_settings": {"rules": {"min_clearance": 0.2}}}}, f)

    if with_schematic:
        sub_entry = ""
        if outside_subsheet:
            sub_entry = '  (sheet (property "Sheetfile" "../escape.kicad_sch"))\n'
        elif with_subsheet:
            sub_entry = '  (sheet (property "Sheetfile" "sub_a.kicad_sch"))\n'
        with open(os.path.join(folder, "demo.kicad_sch"), "w", encoding="utf-8", newline="\n") as f:
            f.write(
                '(kicad_sch (version 20260306) (generator "eeschema") (generator_version "10.0")\n'
                + sub_entry
                + '  (symbol (lib_id "Device:R") (at 10 10 0))\n'
                + ")\n"
            )
        if with_subsheet and subsheet_version is not None:
            with open(os.path.join(folder, "sub_a.kicad_sch"), "w", encoding="utf-8", newline="\n") as f:
                f.write(
                    f'(kicad_sch (version {subsheet_version}) (generator "eeschema") (generator_version "10.0"))\n'
                )
    return pcb_path


def _fake_netlist_runner(netlist_text=SYNTHETIC_NETLIST, returncode=0, stderr=""):
    def _run(cmd, **_kwargs):
        out_path = cmd[cmd.index("--output") + 1]
        if returncode == 0 and netlist_text is not None:
            with open(out_path, "w", encoding="utf-8", newline="\n") as f:
                f.write(netlist_text)
        return subprocess.CompletedProcess(cmd, returncode, "", stderr)
    return _run


class SyntheticUnitTests(unittest.TestCase):
    def test_read_pcb_multi_polygon_outline_copper_and_stale_zone(self):
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td, stale_zone=True)
            before = _snapshot_tree(td)
            proj = dq.DesignProject(td, run_hidden_fn=_fake_netlist_runner())

            ov = proj.read_pcb()
            self.assertEqual(ov["status"], "ok")
            # Multi-polygon board: (0,0)-(40,30) [1200 mm^2] + (50,5)-(70,25) [400 mm^2] - cutout (10,10)-(20,20) [100 mm^2]
            # Union bbox: (0,0)-(70,30) -> width 70 mm, height 30 mm, net area 1500 mm^2.
            ol = ov["outline"]
            self.assertTrue(ol["complete"])
            self.assertEqual(ol["outer_polygon_count"], 2)
            self.assertEqual(ol["cutout_count"], 1)
            self.assertAlmostEqual(ol["width_mm"], 70.0, places=3)
            self.assertAlmostEqual(ol["height_mm"], 30.0, places=3)
            self.assertAlmostEqual(ol["area_mm2"], 1500.0, places=3)
            self.assertEqual(len(ol["polygons"]), 2)
            self.assertEqual([l["name"] for l in ov["copper_layers"]], ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"])
            self.assertTrue(ov["stackup"]["has_stackup"])
            self.assertEqual(ov["stackup"]["copper_finish"], "ENIG")
            self.assertEqual(ov["zones_summary"]["stale_zone_count"], 1)
            self.assertEqual(ov["zones_summary"]["unfilled_zone_count"], 1)
            self.assertIsNotNone(ov["zones_summary"]["stale_fill_warning"])

            # Focused ref read
            u1 = proj.read_pcb(ref="U1")
            self.assertEqual(u1["status"], "ok")
            self.assertEqual(len(u1["footprints"]), 1)
            self.assertEqual(u1["footprints"][0]["side"], "top")
            self.assertEqual(u1["footprints"][0]["pad_count"], 3)

            # Missed ref returns nearest hints
            miss_ref = proj.read_pcb(ref="U2")
            self.assertEqual(miss_ref["status"], "not_found")
            self.assertIn("U1", miss_ref["nearest_hints"])

            # Focused net read with unambiguous leaf resolution (CLK -> /SubA/CLK)
            clk = proj.read_pcb(net="CLK")
            self.assertEqual(clk["status"], "ok")
            self.assertEqual(clk["net"], "/SubA/CLK")
            self.assertEqual(clk["resolution"], "unambiguous_leaf")
            self.assertEqual(clk["track_count"], 1)
            self.assertEqual(clk["arc_count"], 1)
            self.assertEqual(clk["via_count"], 1)
            self.assertEqual(clk["vias"][0]["span"], ["F.Cu", "In1.Cu"])
            self.assertAlmostEqual(clk["vias"][0]["drill_mm"], 0.3, places=3)
            self.assertGreater(clk["routed_length_mm"], 12.0)

            # Ambiguous leaf net on PCB (/SubA/DATA vs /SubB/DATA)
            amb = proj.read_pcb(net="DATA")
            self.assertEqual(amb["status"], "ambiguous")
            self.assertEqual(amb["matches"], ["/SubA/DATA", "/SubB/DATA"])

            # Focused GND net shows stale zone finding
            gnd = proj.read_pcb(net="GND")
            self.assertEqual(gnd["zones"][0]["fill_status"], "stale")
            self.assertEqual(gnd["zones"][0]["stale_findings"][0]["other_net"], "/Power/VCC_3V3")
            self.assertIsNotNone(gnd["stale_fill_warning"])

            # Input files are completely untouched
            self.assertEqual(_snapshot_tree(td), before)

    def test_read_schematic_hierarchy_leaf_resolution_and_unavailable_cases(self):
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td, stale_zone=False)
            proj = dq.DesignProject(td, run_hidden_fn=_fake_netlist_runner())

            ov = proj.read_schematic()
            self.assertEqual(ov["status"], "ok")
            self.assertEqual(ov["component_count"], 2)
            self.assertEqual(ov["net_count"], 5)
            self.assertTrue(len(ov["input_files"]) >= 4)

            # Focus ref: peer pins included
            u1 = proj.read_schematic(ref="U1")
            self.assertEqual(u1["status"], "ok")
            clk_pin = next(p for p in u1["pins"] if p["pin"] == "3")
            self.assertEqual(clk_pin["net"], "/SubA/CLK")
            self.assertEqual(clk_pin["pin_function"], "SCLK")
            self.assertEqual(clk_pin["pin_type"], "output")
            self.assertEqual(clk_pin["peers"][0]["ref"], "R1")
            self.assertEqual(clk_pin["peers"][0]["pin"], "1")

            # Unambiguous leaf resolution (CLK -> /SubA/CLK)
            net_res = proj.read_schematic(net="CLK")
            self.assertEqual(net_res["status"], "ok")
            self.assertEqual(net_res["net"], "/SubA/CLK")
            self.assertEqual(net_res["resolution"], "unambiguous_leaf")
            self.assertEqual(net_res["pin_count"], 2)

            # Ambiguous leaf (/SubA/DATA vs /SubB/DATA)
            amb = proj.read_schematic(net="DATA")
            self.assertEqual(amb["status"], "ambiguous")
            self.assertEqual(amb["matches"], ["/SubA/DATA", "/SubB/DATA"])

            # Miss gives nearest-name hints
            miss = proj.read_schematic(net="CLKK")
            self.assertEqual(miss["status"], "not_found")
            self.assertIn("/SubA/CLK", miss["nearest_hints"])
            miss_r = proj.read_schematic(ref="U9")
            self.assertEqual(miss_r["status"], "not_found")
            self.assertIn("U1", miss_r["nearest_hints"])

        # Missing schematic -> unavailable
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td, with_schematic=False)
            res = dq.DesignProject(td, run_hidden_fn=_fake_netlist_runner()).read_schematic()
            self.assertEqual(res["status"], "unavailable")
            self.assertEqual(res["refusal_code"], "no_schematic")

        # Missing sub-sheet -> unavailable
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td, with_subsheet=True, subsheet_version=None)
            res = dq.DesignProject(td, run_hidden_fn=_fake_netlist_runner()).read_schematic()
            self.assertEqual(res["status"], "unavailable")
            self.assertEqual(res["refusal_code"], "missing_sheet")

        # Outside sub-sheet traversal -> unavailable
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td, outside_subsheet=True)
            res = dq.DesignProject(td, run_hidden_fn=_fake_netlist_runner()).read_schematic()
            self.assertEqual(res["status"], "unavailable")
            self.assertEqual(res["refusal_code"], "outside_sheet")

        # Unsupported schema 20261031 -> unavailable without running kicad-cli
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td, subsheet_version=20261031)
            def _forbid(*_a, **_kw):
                raise AssertionError("kicad-cli must not run on unsupported schema")
            res = dq.DesignProject(td, run_hidden_fn=_forbid).read_schematic()
            self.assertEqual(res["status"], "unavailable")
            self.assertEqual(res["refusal_code"], "schematic_schema_mismatch")

        # Missing kicad-cli -> unavailable
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td)
            def _missing_cli(*_a, **_kw):
                raise FileNotFoundError("kicad-cli")
            res = dq.DesignProject(td, run_hidden_fn=_missing_cli).read_schematic()
            self.assertEqual(res["status"], "unavailable")
            self.assertEqual(res["refusal_code"], "kicad_cli_unavailable")

        # Non-zero kicad-cli exit -> unavailable
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td)
            res = dq.DesignProject(td, run_hidden_fn=_fake_netlist_runner(returncode=2, stderr="boom")).read_schematic()
            self.assertEqual(res["status"], "unavailable")
            self.assertEqual(res["refusal_code"], "netlist_export_failed")

        # Unparseable netlist -> unavailable
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td)
            res = dq.DesignProject(td, run_hidden_fn=_fake_netlist_runner(netlist_text="(not_export)")).read_schematic()
            self.assertEqual(res["status"], "unavailable")
            self.assertEqual(res["refusal_code"], "netlist_parse_failed")

    def test_query_design_depth_pagination_stability_and_path_guards(self):
        with tempfile.TemporaryDirectory() as td:
            pcb_path = _write_synthetic_project(td)
            proj = dq.DesignProject(td)

            # Page 1 of footprints (limit=1), deterministic cursor across two runs
            p1_a = proj.query_design(path=["kicad_pcb", "footprint"], depth=1, limit=1)
            p1_b = proj.query_design(path=["kicad_pcb", "footprint"], depth=1, limit=1)
            self.assertEqual(dq.canonical_json(p1_a), dq.canonical_json(p1_b))
            self.assertEqual(p1_a["matched_total"], 3)
            self.assertEqual(p1_a["returned_count"], 1)
            self.assertTrue(p1_a["has_more"])
            self.assertTrue(p1_a["truncated"])
            self.assertIsNotNone(p1_a["next_cursor"])

            # Page 2 and Page 3 via opaque cursor
            p2 = proj.query_design(path=["kicad_pcb", "footprint"], depth=1, limit=1, cursor=p1_a["next_cursor"])
            self.assertEqual(p2["offset"], 1)
            self.assertTrue(p2["has_more"])
            p3 = proj.query_design(path=["kicad_pcb", "footprint"], depth=1, limit=1, cursor=p2["next_cursor"])
            self.assertEqual(p3["offset"], 2)
            self.assertFalse(p3["has_more"])
            self.assertIsNone(p3["next_cursor"])

            # Depth 0 vs depth 5
            d0 = proj.query_design(path=["kicad_pcb", "zone"], depth=0, limit=5)
            self.assertEqual(d0["matched_total"], 2)
            self.assertTrue(d0["nodes"][0]["sexpr"]["_truncated_depth"])
            d5 = proj.query_design(path=["kicad_pcb", "zone"], depth=5, limit=5)
            self.assertEqual(d5["nodes"][0]["sexpr"][0], "zone")

            # Query schematic and dru files
            sch_q = proj.query_design(path=["kicad_sch", "symbol"], file="schematic", depth=2)
            self.assertEqual(sch_q["matched_total"], 1)
            dru_q = proj.query_design(path=["rule"], file="dru", depth=2)
            self.assertEqual(dru_q["matched_total"], 2)

            # Depth out of bounds rejected
            with self.assertRaises(dq.DesignQueryError) as ctx:
                proj.query_design(path=["kicad_pcb"], depth=6)
            self.assertEqual(ctx.exception.code, "invalid_argument")

            # Path traversal rejected
            with self.assertRaises(dq.DesignQueryError) as ctx:
                proj.query_design(path=["kicad_pcb"], file="../escape.kicad_pcb")
            self.assertEqual(ctx.exception.code, "path_outside_project")

            # Mismatched cursor rejected
            with self.assertRaises(dq.DesignQueryError) as ctx:
                proj.query_design(path=["kicad_pcb", "zone"], depth=1, limit=1, cursor=p1_a["next_cursor"])
            self.assertEqual(ctx.exception.code, "invalid_cursor")

            # Stale cursor rejected if file changes
            with open(pcb_path, "a", encoding="utf-8") as f:
                f.write("\n")
            with self.assertRaises(dq.DesignQueryError) as ctx:
                proj.query_design(path=["kicad_pcb", "footprint"], depth=1, limit=1, cursor=p1_a["next_cursor"])
            self.assertEqual(ctx.exception.code, "stale_cursor")

    def test_get_checks_explicit_coverage_and_never_false_pass(self):
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td)
            proj = dq.DesignProject(td)

            # 1. No check files -> not_run, waived DRU rule still visible
            empty = proj.get_checks()
            self.assertFalse(empty["ran"])
            self.assertFalse(empty["drc_ran"])
            self.assertFalse(empty["erc_ran"])
            self.assertFalse(empty["audit_ran"])
            self.assertEqual(empty["verdict"], "not_run")
            self.assertTrue(any(c["key"] == "waived_silk" for c in empty["checks_off"]))
            self.assertTrue(any("DRC" in u for u in empty["unchecked_limits"]))

            # 2. DRC clean only -> incomplete (ERC & audit did not run)
            drc_path = os.path.join(td, "demo.drc.json")
            with open(drc_path, "w", encoding="utf-8") as f:
                json.dump({
                    "kicad_version": "10.0.9",
                    "violations": [],
                    "unconnected_items": [],
                    "ignored_checks": [{"key": "silk_over_copper", "description": "Silk over copper"}],
                }, f)
            drc_only = proj.get_checks()
            self.assertTrue(drc_only["ran"])
            self.assertTrue(drc_only["drc_ran"])
            self.assertFalse(drc_only["erc_ran"])
            self.assertEqual(drc_only["verdict"], "incomplete")
            self.assertTrue(any(c["key"] == "silk_over_copper" for c in drc_only["checks_off"]))

            # 3. Complete DRC + ERC + Audit all clean -> pass
            erc_path = os.path.join(td, "demo.erc.json")
            with open(erc_path, "w", encoding="utf-8") as f:
                json.dump({"kicad_version": "10.0.9", "sheets": [{"path": "/", "violations": []}], "ignored_checks": []}, f)
            audit_path = os.path.join(td, "demo.audit.json")
            with open(audit_path, "w", encoding="utf-8") as f:
                json.dump({"verdict": {"verdict": "complete-clean", "checks_not_run": []}}, f)
            all_pass = proj.get_checks()
            self.assertTrue(all_pass["drc_ran"] and all_pass["erc_ran"] and all_pass["audit_ran"])
            self.assertEqual(all_pass["verdict"], "pass")

            # 4. DRC error + Audit unchecked limit -> fail
            with open(drc_path, "w", encoding="utf-8") as f:
                json.dump({
                    "kicad_version": "10.0.9",
                    "violations": [{
                        "type": "clearance",
                        "severity": "error",
                        "description": "Clearance violation",
                        "items": [{"description": "Track on CLK"}],
                    }],
                    "unconnected_items": [],
                }, f)
            with open(audit_path, "w", encoding="utf-8") as f:
                json.dump({
                    "verdict": {"verdict": "drc-failed", "checks_not_run": ["via_stubs"]},
                    "fab_profile": {"unchecked_limits": ["min_solder_mask_bridge"]},
                    "finding_order": {
                        "rows": [{"number": 1, "code": "clearance.short", "group": "cannot_work",
                                  "object": "U1:3", "findings": [{"message": "short"}]}]
                    },
                }, f)
            failed = proj.get_checks()
            self.assertEqual(failed["verdict"], "fail")
            self.assertTrue(any("via_stubs" in u for u in failed["unchecked_limits"]))
            self.assertTrue(any("min_solder_mask_bridge" in u for u in failed["unchecked_limits"]))
            self.assertTrue(any(f["id"] == "F1" and f["code"] == "clearance.short" for f in failed["findings"]))

            # 5. Review record JSON with ERC not run
            rev_path = os.path.join(td, "demo.review.json")
            with open(rev_path, "w", encoding="utf-8") as f:
                json.dump({
                    "schema": rr.SCHEMA_NAME,
                    "schema_version": rr.SCHEMA_VERSION,
                    "drc": {
                        "output": {"violations": 0, "types_at_limit": []},
                        "new": [],
                        "checks_off": [{"key": "courtyard_overlap", "description": "Courtyard"}],
                    },
                    "open_pins": {"erc": {"status": "not run", "reason": "no schematic"}, "pins": []},
                    "audit": {"verdict": "complete-clean", "sections": []},
                    "not_shown": ["Thermal behaviour is not shown."],
                    "rules": {"not_supported": ["custom_rule_x"]},
                }, f)
            os.remove(drc_path)
            os.remove(erc_path)
            os.remove(audit_path)
            rev_chk = proj.get_checks()
            self.assertTrue(rev_chk["drc_ran"])
            self.assertFalse(rev_chk["erc_ran"])
            self.assertTrue(rev_chk["audit_ran"])
            self.assertEqual(rev_chk["verdict"], "incomplete")
            self.assertTrue(any("Thermal behaviour" in u for u in rev_chk["unchecked_limits"]))

            # 6. Corrupt JSON -> error (never pass)
            with open(drc_path, "w", encoding="utf-8") as f:
                f.write("{broken")
            corrupt = proj.get_checks()
            self.assertEqual(corrupt["verdict"], "error")
            self.assertEqual(corrupt["status"], "error")

    def test_verify_claims_confirmed_refuted_and_unknown(self):
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td, stale_zone=True)
            audit_path = os.path.join(td, "demo.audit.json")
            with open(audit_path, "w", encoding="utf-8") as f:
                json.dump({
                    "verdict": {"verdict": "incomplete", "checks_not_run": []},
                    "finding_order": {
                        "rows": [{"number": 1, "code": "pin.open_input", "group": "unreliable",
                                  "object": "U1:1", "findings": [{"message": "Open input"}]}]
                    },
                }, f)

            proj = dq.DesignProject(td, run_hidden_fn=_fake_netlist_runner())
            claims = [
                # Valid claims -> confirmed
                {"claim_id": "c_part_ok", "type": "part", "ref": "R1", "value": "10k", "side": "bottom"},
                {"claim_id": "c_net_leaf", "type": "net", "net": "CLK", "source": "schematic", "pin_count": 2},
                {"claim_id": "c_sch_ok", "type": "schematic_connection", "ref": "U1", "pin": "3", "net": "CLK",
                 "pin_function": "SCLK", "pin_type": "output"},
                {"claim_id": "c_pad_ok", "type": "pcb_pad", "ref": "U1", "pad": "2", "net": "GND", "layer": "F.Cu"},
                {"claim_id": "c_via_ok", "type": "pcb_via", "net": "CLK", "layer": "In1.Cu", "drill_mm": 0.3},
                {"claim_id": "c_layer_ok", "type": "pcb_layer", "layer": "In1.Cu", "net": "GND"},
                {"claim_id": "c_pour_exists", "type": "pcb_pour", "net": "VCC_3V3", "layer": "F.Cu", "filled": True},
                {"claim_id": "c_find_ok", "type": "finding_id", "finding_id": "pin.open_input"},

                # Seeded false claims -> refuted
                {"claim_id": "f_wrong_pin", "type": "schematic_connection", "ref": "U1", "pin": "99", "net": "GND"},
                {"claim_id": "f_swapped_net", "type": "schematic_connection", "ref": "U1", "pin": "3", "net": "GND"},
                {"claim_id": "f_via_wrong_layer", "type": "pcb_via", "net": "CLK", "layer": "B.Cu"},
                {"claim_id": "f_stale_pour", "type": "pcb_pour", "net": "GND", "layer": "In1.Cu", "filled": True},
                {"claim_id": "f_unfilled_pour", "type": "pcb_pour", "net": "VCC_3V3", "layer": "B.Cu", "filled": True},
                {"claim_id": "f_missing_finding", "type": "finding_id", "finding_id": "NO_SUCH_FINDING"},
                {"claim_id": "f_missing_part", "type": "part", "ref": "U999"},
                {"claim_id": "f_missing_layer", "type": "pcb_layer", "layer": "In9.Cu"},

                # Unresolvable claims -> unknown
                {"claim_id": "u_ambig_net", "type": "schematic_connection", "ref": "U1", "pin": "4", "net": "DATA"},
                {"claim_id": "u_stale_conn", "type": "pcb_pour", "net": "GND", "layer": "In1.Cu", "connected": True},
                {"claim_id": "u_unrun_erc", "type": "finding_id", "finding_id": "pin_not_connected", "source": "erc"},
                {"claim_id": "u_bad_type", "type": "magic_oracle", "ref": "U1"},
            ]
            res = proj.verify_claims(claims=claims)
            by_id = {r["claim_id"]: r for r in res["results"]}

            for cid in ("c_part_ok", "c_net_leaf", "c_sch_ok", "c_pad_ok", "c_via_ok",
                        "c_layer_ok", "c_pour_exists", "c_find_ok"):
                self.assertEqual(by_id[cid]["status"], "confirmed", f"{cid}: {by_id[cid]}")
            for cid in ("f_wrong_pin", "f_swapped_net", "f_via_wrong_layer", "f_stale_pour",
                        "f_unfilled_pour", "f_missing_finding", "f_missing_part", "f_missing_layer"):
                self.assertEqual(by_id[cid]["status"], "refuted", f"{cid}: {by_id[cid]}")
            for cid in ("u_ambig_net", "u_stale_conn", "u_unrun_erc", "u_bad_type"):
                self.assertEqual(by_id[cid]["status"], "unknown", f"{cid}: {by_id[cid]}")

            # Missing schematic -> schematic claims are strictly unknown
            with tempfile.TemporaryDirectory() as td2:
                _write_synthetic_project(td2, with_schematic=False)
                p2 = dq.DesignProject(td2)
                r2 = p2.verify_claims(claims=[
                    {"claim_id": "u_no_sch", "type": "schematic_connection", "ref": "U1", "pin": "3", "net": "CLK"},
                    {"claim_id": "u_no_chk", "type": "finding_id", "finding_id": "pin.open_input"},
                ])
                self.assertEqual(r2["summary"]["unknown"], 2)

            # Claims limit enforcement
            with self.assertRaises(dq.DesignQueryError) as ctx:
                proj.verify_claims(claims=[{"type": "part", "ref": "U1"}] * (dq.MAX_CLAIMS + 1))
            self.assertEqual(ctx.exception.code, "too_many_claims")

    def test_board_summary_md_escaping_and_determinism(self):
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td, stale_zone=True)
            proj = dq.DesignProject(td)
            s1 = proj.board_summary_md()
            s2 = proj.board_summary_md()
            self.assertEqual(dq.canonical_json(s1), dq.canonical_json(s2))
            md = s1["markdown"]
            self.assertIn("70.0000 x 30.0000 mm", md)
            self.assertIn("ENIG", md)
            self.assertIn("## Board outline polygons", md)
            self.assertIn("## Zone fill warnings", md)
            self.assertIn("## Input file SHA-256 hashes", md)
            self.assertIn(s1["input_manifest_sha256"], md)
            # Untrusted text escaping helper removes raw angle brackets and pipes
            esc = dq._md_escape("bad|<script>\x07`link`[a]")
            self.assertNotIn("<script>", esc)
            self.assertNotIn("\x07", esc)

    def test_mcp_stdio_protocol_ndjson_and_content_length_and_zero_network(self):
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td)
            proj = dq.DesignProject(td, run_hidden_fn=_fake_netlist_runner())
            server = dq.StdioMcpServer(proj)

            def _block_network(*_args, **_kwargs):
                raise AssertionError("Network access is strictly forbidden")

            # Block all socket creation while running every MCP and CLI operation
            with mock.patch.object(socket, "socket", side_effect=_block_network), \
                 mock.patch.object(socket, "create_connection", side_effect=_block_network), \
                 mock.patch.object(socket, "getaddrinfo", side_effect=_block_network):
                requests = [
                    {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
                    {"jsonrpc": "2.0", "method": "notifications/initialized"},
                    {"jsonrpc": "2.0", "id": 2, "method": "ping"},
                    {"jsonrpc": "2.0", "id": 3, "method": "tools/list"},
                    {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "read_schematic", "arguments": {"ref": "U1"}}},
                    {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "read_pcb", "arguments": {"net": "CLK"}}},
                    {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "query_design", "arguments": {"path": ["kicad_pcb", "zone"], "depth": 1}}},
                    {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "get_checks", "arguments": {}}},
                    {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "verify_claims", "arguments": {"claims": [{"type": "pcb_via", "net": "CLK", "layer": "B.Cu"}]}}},
                    {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "board_summary_md", "arguments": {}}},
                    {"jsonrpc": "2.0", "id": 10, "method": "tools/call", "params": {"name": "read_pcb", "arguments": {"bogus": 1}}},
                    {"jsonrpc": "2.0", "id": 11, "method": "tools/call", "params": {"name": "no_such_tool", "arguments": {}}},
                    {"jsonrpc": "2.0", "id": 12, "method": "unknown/method"},
                ]
                in_buf = io.BytesIO(b"".join((json.dumps(r) + "\n").encode("utf-8") for r in requests) + b"{bad json\n")
                out_buf = io.BytesIO()
                server.serve(in_buf, out_buf)

            lines = [json.loads(line) for line in out_buf.getvalue().decode("utf-8").splitlines() if line.strip()]
            # 12 requests with ids + 1 parse error = 13 responses (notification produces none)
            self.assertEqual(len(lines), 13)
            by_id = {m["id"]: m for m in lines if m.get("id") is not None}
            self.assertEqual(by_id[1]["result"]["serverInfo"]["name"], dq.MCP_SERVER_NAME)
            self.assertEqual(by_id[2]["result"], {})
            tool_names = [t["name"] for t in by_id[3]["result"]["tools"]]
            self.assertEqual(tool_names, [
                "read_schematic", "read_pcb", "query_design", "get_checks", "verify_claims", "board_summary_md",
            ])
            self.assertTrue(all(t["annotations"]["readOnlyHint"] for t in by_id[3]["result"]["tools"]))
            self.assertEqual(by_id[4]["result"]["structuredContent"]["status"], "ok")
            self.assertEqual(by_id[5]["result"]["structuredContent"]["net"], "/SubA/CLK")
            self.assertEqual(by_id[6]["result"]["structuredContent"]["matched_total"], 2)
            self.assertEqual(by_id[7]["result"]["structuredContent"]["verdict"], "not_run")
            self.assertEqual(by_id[8]["result"]["structuredContent"]["summary"]["refuted"], 1)
            self.assertIn("# Board summary:", by_id[9]["result"]["structuredContent"]["markdown"])
            self.assertTrue(by_id[10]["result"]["isError"])
            self.assertEqual(by_id[11]["error"]["code"], -32602)
            self.assertEqual(by_id[12]["error"]["code"], -32601)
            self.assertEqual(lines[-1]["error"]["code"], -32700)

            # Content-Length framing support
            body = json.dumps({"jsonrpc": "2.0", "id": 99, "method": "ping"}).encode("utf-8")
            cl_in = io.BytesIO(f"Content-Length: {len(body)}\r\n\r\n".encode("ascii") + body)
            cl_out = io.BytesIO()
            server.serve(cl_in, cl_out)
            raw_out = cl_out.getvalue()
            self.assertTrue(raw_out.startswith(b"Content-Length: "))
            self.assertIn(b'"id":99', raw_out)

    def test_cli_entry_points_and_strict_exit_codes(self):
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td)
            claims_file = os.path.join(td, "claims.json")
            with open(claims_file, "w", encoding="utf-8") as f:
                json.dump([{"type": "part", "ref": "U1"}, {"type": "part", "ref": "NOPE"}], f)

            # Verify CLI read_pcb, query_design, get_checks, verify_claims (--strict -> 2), board_summary_md --raw
            def _run_cli(argv):
                out, err = io.StringIO(), io.StringIO()
                with redirect_stdout(out), redirect_stderr(err):
                    rc = dq.main(argv)
                return rc, out.getvalue(), err.getvalue()

            rc, out, _ = _run_cli(["--project", td, "read_pcb"])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(out)["status"], "ok")

            rc, out, _ = _run_cli(["read_pcb", "--project", td, "--ref", "U1"])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(out)["footprints"][0]["ref"], "U1")

            rc, out, _ = _run_cli(["--project", td, "query_design", "--path", "kicad_pcb,zone", "--depth", "1"])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(out)["matched_total"], 2)

            rc, out, _ = _run_cli(["--project", td, "get_checks"])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(out)["verdict"], "not_run")

            rc, out, _ = _run_cli(["--project", td, "verify_claims", "--claims", claims_file, "--strict"])
            self.assertEqual(rc, 2)
            self.assertEqual(json.loads(out)["summary"]["refuted"], 1)

            rc, out, _ = _run_cli(["--project", td, "board_summary_md", "--raw"])
            self.assertEqual(rc, 0)
            self.assertTrue(out.startswith("# Board summary: demo"))

            # Missing --project -> exit 64
            rc, _, _ = _run_cli(["read_pcb"])
            self.assertEqual(rc, 64)

            # Missing project folder -> exit 1
            rc, _, _ = _run_cli(["--project", os.path.join(td, "does_not_exist"), "read_pcb"])
            self.assertEqual(rc, 1)

            # @FILE claims, {"claims": [...]} wrapper, JSON array --path, and read_schematic CLI
            wrapped = os.path.join(td, "wrapped.json")
            with open(wrapped, "w", encoding="utf-8") as f:
                json.dump({"claims": [{"type": "part", "ref": "U1"}]}, f)
            rc, out, _ = _run_cli(["--project", td, "verify_claims", "--claims", "@" + wrapped, "--strict"])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(out)["summary"]["confirmed"], 1)

            rc, out, _ = _run_cli(["--project", td, "query_design", "--path", '["kicad_pcb","zone"]', "--depth", "0"])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(out)["matched_total"], 2)

            rc, _, _ = _run_cli(["--project", td, "read_pcb", "--ref", "U1", "--net", "GND"])
            self.assertEqual(rc, 1)

    def test_project_selection_sandbox_outlines_and_zone_edge_cases(self):
        # 1. File selection, multiple PCBs, sym-lib-table sandbox copy
        with tempfile.TemporaryDirectory() as td:
            with self.assertRaises(dq.DesignQueryError):
                dq.DesignProject(td)  # empty folder
            bad_file = os.path.join(td, "notes.txt")
            with open(bad_file, "w", encoding="utf-8") as f:
                f.write("hi")
            with self.assertRaises(dq.DesignQueryError):
                dq.DesignProject(bad_file)

            sub = os.path.join(td, "myproj")
            os.makedirs(sub)
            p1 = _write_synthetic_project(sub)
            p2 = os.path.join(sub, "other.kicad_pcb")
            shutil.copyfile(p1, p2)
            with self.assertRaises(dq.DesignQueryError) as ctx:
                dq.DesignProject(sub)
            self.assertEqual(ctx.exception.code, "ambiguous_project")
            # Explicit --board resolves ambiguity; non-.kicad_pcb rejected
            self.assertEqual(dq.DesignProject(sub, board_name="other.kicad_pcb").board_name, "other")
            with self.assertRaises(dq.DesignQueryError):
                dq.DesignProject(sub, board_name="demo.kicad_pro")
            # Folder-name match resolves ambiguity automatically
            p3 = os.path.join(sub, "myproj.kicad_pcb")
            shutil.copyfile(p1, p3)
            self.assertEqual(dq.DesignProject(sub).board_name, "myproj")
            # Direct .kicad_pcb file path works
            self.assertEqual(dq.DesignProject(p1).board_name, "demo")

            # sym-lib-table with ${KIPRJMOD} and relative library URI copied into sandbox
            with open(os.path.join(sub, "local.kicad_sym"), "w", encoding="utf-8") as f:
                f.write("(kicad_symbol_lib)\n")
            os.makedirs(os.path.join(sub, "libs"), exist_ok=True)
            with open(os.path.join(sub, "libs", "extra.kicad_sym"), "w", encoding="utf-8") as f:
                f.write("(kicad_symbol_lib)\n")
            with open(os.path.join(sub, "sym-lib-table"), "w", encoding="utf-8") as f:
                f.write(
                    '(sym_lib_table (version 7)\n'
                    '  (lib (name "L1") (uri "${KIPRJMOD}/local.kicad_sym"))\n'
                    '  (lib (name "L2") (uri "libs/extra.kicad_sym"))\n'
                    '  (lib (name "Escape") (uri "../outside.kicad_sym"))\n'
                    ')\n'
                )
            proj = dq.DesignProject(p1, run_hidden_fn=_fake_netlist_runner())
            self.assertEqual(proj.read_schematic()["status"], "ok")

        # 2. Board with open outline gap, no stackup, teardrop zone, net-tie overlapping fill, removable pad
        edge_pcb = """(kicad_pcb (version 20260206) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
          (net 0 "") (net 1 "GND") (net 2 "AGND") (net 3 "SIG")
          (gr_line (start 0 0) (end 10 0) (layer "Edge.Cuts"))
          (footprint "NT:NT2" (layer "F.Cu") (at 5 5 0) (dnp yes)
            (property "Reference" "NT1") (property "Value" "Tie")
            (net_tie_pad_groups "1,2")
            (pad "1" smd rect (at -0.5 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "GND"))
            (pad "2" smd rect (at 0.5 0) (size 0.5 0.5) (layers "F.Cu") (net 2 "AGND"))
          )
          (footprint "TH:P1" (layer "F.Cu") (at 15 5 0)
            (property "Reference" "J1") (property "Value" "Conn")
            (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (remove_unused_layers yes) (net 3 "SIG"))
          )
          (zone (net 1) (net_name "GND") (layer "F.Cu") (uuid "z-unnamed")
            (polygon (pts (xy 0 0) (xy 20 0) (xy 20 10) (xy 0 10)))
            (filled_polygon (layer "F.Cu") (pts (xy 1 1) (xy 10 1) (xy 10 9) (xy 1 9)))
          )
          (zone (net 1) (net_name "GND") (layer "F.Cu") (name "$teardrop_padvia$")
            (polygon (pts (xy 0 0) (xy 2 0) (xy 2 2) (xy 0 2)))
          )
        )
        """
        with tempfile.TemporaryDirectory() as td:
            pcb_p = os.path.join(td, "edge.kicad_pcb")
            with open(pcb_p, "w", encoding="utf-8") as f:
                f.write(edge_pcb)
            proj = dq.DesignProject(pcb_p)
            ov = proj.read_pcb()
            self.assertFalse(ov["outline"]["complete"])
            self.assertTrue(len(ov["outline"]["warnings"]) >= 1)
            # Net-tie pad 2 (AGND) inside GND zone fill is NOT flagged stale!
            self.assertEqual(ov["zones_summary"]["stale_zone_count"], 0)
            self.assertEqual(ov["zones"][0]["name"], "z-unnamed")
            md = proj.board_summary_md()["markdown"]
            self.assertIn("## Outline warnings", md)
            self.assertIn("No explicit `(stackup ...)` table", md)
            self.assertTrue(proj.read_pcb(ref="NT1")["footprints"][0]["dnp"])

    def test_detailed_checks_claims_cursors_and_mcp_error_paths(self):
        with tempfile.TemporaryDirectory() as td:
            _write_synthetic_project(td, stale_zone=True)
            # Standalone ERC with excluded item, error, warning, and ignored checks
            erc_p = os.path.join(td, "demo.erc.json")
            with open(erc_p, "w", encoding="utf-8") as f:
                json.dump({
                    "sheets": [{"path": "/", "violations": [
                        {"type": "pin_not_connected", "severity": "error", "description": "open", "items": [{"description": "U1:4"}]},
                        {"type": "lib_symbol_mismatch", "severity": "warning", "description": "warn", "items": []},
                        {"type": "power_pin_not_driven", "severity": "error", "excluded": True, "description": "ign", "items": []},
                    ]}],
                    "ignored_checks": [{"key": "wire_dangling", "description": "Dangling"}, "legacy_key"],
                }, f)
            # Audit JSON with embedded drc_counts and audit sections
            aud_p = os.path.join(td, "demo.audit.json")
            with open(aud_p, "w", encoding="utf-8") as f:
                json.dump({
                    "verdict": {"verdict": "complete-clean", "checks_not_run": []},
                    "drc_counts": {"ran": True, "violations": 0},
                    "open_pins": {"status": "partial", "findings": [{"code": "pin.open_input", "reference": "U1", "message": "open"}]},
                }, f)
            proj = dq.DesignProject(td, run_hidden_fn=_fake_netlist_runner())
            chk = proj.get_checks()
            self.assertTrue(chk["erc_ran"] and chk["drc_ran"] and chk["audit_ran"])
            self.assertEqual(chk["verdict"], "fail")  # ERC has 1 error
            self.assertEqual(chk["stages"]["erc"]["warnings"], 1)

            # Review record with complete ERC, audit sections, and finding_order
            rev_p = os.path.join(td, "demo.review.json")
            with open(rev_p, "w", encoding="utf-8") as f:
                json.dump({
                    "schema": rr.SCHEMA_NAME,
                    "schema_version": rr.SCHEMA_VERSION,
                    "drc": {"output": {"violations": 0, "types_at_limit": ["clearance"]}, "new": [], "checks_off": []},
                    "open_pins": {
                        "erc": {"status": "complete", "messages": 1, "types": {"pin_not_connected": 1}, "checks_off": ["pin_not_driven"]},
                        "pins": [{"reference": "U1", "pin": "4", "erc": [{"type": "pin_not_connected", "severity": "error", "description": "open"}]}],
                    },
                    "audit": {
                        "verdict": "complete-clean",
                        "sections": [{"key": "via_stubs", "not_checked": ["status"], "finding_count": 1,
                                      "findings": [{"code": "via.stub", "object": "CLK", "message": "long"}]}],
                    },
                    "finding_order": {"rows": [{"number": 1, "code": "via.stub", "group": "quality", "object": "CLK",
                                                "findings": [{"message": "long"}]}]},
                }, f)
            os.remove(erc_p)
            os.remove(aud_p)
            rchk = proj.get_checks()
            self.assertTrue(rchk["erc_ran"])
            self.assertTrue(any(f["id"] == "F1" for f in rchk["findings"]))
            self.assertTrue(any("via_stubs.status" in u for u in rchk["unchecked_limits"]))

            # Detailed verify_claims coverage across all branches
            claims = [
                "not-a-dict",
                {"type": "part"},
                {"type": "part", "ref": "U1", "source": "schematic", "value": "MCU", "footprint": "Package_SO:SOIC-8"},
                {"type": "part", "ref": "U1", "source": "schematic", "value": "WRONG"},
                {"type": "part", "ref": "U1", "source": "schematic", "footprint": "WRONG"},
                {"type": "part", "ref": "NO_SCH", "source": "schematic"},
                {"type": "part", "ref": "U1", "source": "pcb", "value": "WRONG"},
                {"type": "part", "ref": "U1", "source": "pcb", "footprint": "WRONG"},
                {"type": "part", "ref": "U1", "source": "pcb", "layer": "B.Cu"},
                {"type": "part", "ref": "U1", "source": "pcb", "side": "bottom"},
                {"type": "net"},
                {"type": "net", "net": "CLK", "source": "pcb", "pin_count": 2},
                {"type": "net", "net": "CLK", "source": "pcb", "pin_count": 99},
                {"type": "net", "net": "DATA", "source": "pcb"},
                {"type": "net", "net": "NO_NET", "source": "pcb"},
                {"type": "net", "net": "DATA", "source": "schematic"},
                {"type": "net", "net": "NO_NET", "source": "schematic"},
                {"type": "net", "net": "CLK", "source": "schematic", "pin_count": 99},
                {"type": "schematic_connection", "ref": "U1"},
                {"type": "schematic_connection", "ref": "U1", "pin": "3", "net": "CLK", "pin_function": "WRONG"},
                {"type": "schematic_connection", "ref": "U1", "pin": "3", "net": "CLK", "pin_type": "WRONG"},
                {"type": "pcb_pad", "ref": "U1"},
                {"type": "pcb_pad", "ref": "NO_FP", "pad": "1"},
                {"type": "pcb_pad", "ref": "U1", "pad": "99"},
                {"type": "pcb_pad", "ref": "U1", "pad": "2", "net": "CLK"},
                {"type": "pcb_via", "net": "CLK", "layers": ["F.Cu", "In1.Cu"], "x_mm": 18.0, "y_mm": 5.0, "drill_mm": 0.3},
                {"type": "pcb_via", "net": "CLK", "x_mm": 0.0, "y_mm": 0.0},
                {"type": "pcb_via", "net": "CLK", "drill_mm": 0.9},
                {"type": "pcb_via", "net": "NO_NET"},
                {"type": "pcb_via", "layer": "In9.Cu"},
                {"type": "pcb_via", "layers": ["In9.Cu"]},
                {"type": "pcb_layer"},
                {"type": "pcb_layer", "layer": "F.Cu"},
                {"type": "pcb_layer", "layer": "B.Cu", "net": "VCC_3V3"},
                {"type": "pcb_pour"},
                {"type": "pcb_pour", "net": "GND", "layer": "In1.Cu", "fresh": True},
                {"type": "pcb_pour", "net": "GND", "layer": "B.Cu"},
                {"type": "pcb_pour", "net": "NO_ZONE_NET"},
                {"type": "finding_id"},
                {"type": "pcb_via", "net": "CLK", "drill_mm": "not-a-number"},
            ]
            res = proj.verify_claims(claims=claims)
            self.assertEqual(res["summary"]["total"], len(claims))
            self.assertEqual(res["results"][-1]["status"], "unknown")
            self.assertGreater(res["summary"]["confirmed"], 0)
            self.assertGreater(res["summary"]["refuted"], 0)
            self.assertGreater(res["summary"]["unknown"], 0)

            # Malformed cursors and MCP protocol errors
            for bad_cur in ("", "!!!not_base64!!!", dq.DesignProject._encode_cursor({"v": 99})):
                with self.assertRaises(dq.DesignQueryError):
                    proj.query_design(path=["kicad_pcb"], cursor=bad_cur)

            srv = dq.StdioMcpServer(proj)
            self.assertEqual(srv.handle_message("bad")["error"]["code"], -32600)
            self.assertEqual(srv.handle_message({"jsonrpc": "2.0", "id": 1})["error"]["code"], -32600)
            self.assertEqual(srv.handle_message({"jsonrpc": "2.0", "id": 1, "method": "ping", "params": []})["error"]["code"], -32602)
            self.assertIsNone(srv.handle_message({"jsonrpc": "2.0", "method": "unknown_notify"}))
            # Bad Content-Length header (non-integer or negative) handled cleanly
            for hdr in (b"Content-Length: nope\r\n\r\n", b"Content-Length: -5\r\n\r\n"):
                out_cl = io.BytesIO()
                srv.serve(io.BytesIO(hdr), out_cl)
                self.assertIn(b"-32700", out_cl.getvalue())


class LiveKiCadDemoTests(unittest.TestCase):
    """Live KiCad 10.0.9 CLI and stdio MCP checks on pic_programmer and StickHub."""

    def _require_live_demos(self):
        require = os.environ.get("KR_REQUIRE_LIVE") == "1"
        demo_root = _find_demo_root()
        if not _has_kicad_cli():
            msg = "kicad-cli is not on PATH"
            if require:
                self.fail(msg)
            self.skipTest(msg)
        if not demo_root:
            msg = "KiCad demos folder not found"
            if require:
                self.fail(msg)
            self.skipTest(msg)
        pic = os.path.join(demo_root, "pic_programmer", "pic_programmer.kicad_pcb")
        stick = os.path.join(demo_root, "stickhub", "StickHub.kicad_pcb")
        for path in (pic, stick):
            if not os.path.isfile(path):
                msg = f"Missing KiCad demo board: {path}"
                if require:
                    self.fail(msg)
                self.skipTest(msg)
        return pic, stick

    def _run_mcp_session(self, board_path, messages):
        payload = "".join(json.dumps(m) + "\n" for m in messages).encode("utf-8")
        proc = subprocess.run(
            [sys.executable, SCRIPT_PATH, "--project", board_path, "serve-mcp"],
            input=payload,
            capture_output=True,
            timeout=90,
            check=True,
        )
        return [json.loads(line) for line in proc.stdout.decode("utf-8").splitlines() if line.strip()]

    def test_live_pic_programmer_and_stickhub_cli_and_mcp(self):
        pic_src, stick_src = self._require_live_demos()

        with tempfile.TemporaryDirectory(prefix="hr_mcp_live_") as td:
            pic_dir = os.path.join(td, "pic_programmer")
            stick_dir = os.path.join(td, "stickhub")
            shutil.copytree(os.path.dirname(pic_src), pic_dir)
            shutil.copytree(os.path.dirname(stick_src), stick_dir)

            pic_before = _snapshot_tree(pic_dir)
            stick_before = _snapshot_tree(stick_dir)

            pic_pcb = os.path.join(pic_dir, "pic_programmer.kicad_pcb")
            stick_pcb = os.path.join(stick_dir, "StickHub.kicad_pcb")

            # 1. CLI determinism and all 6 operations on pic_programmer (hierarchical schematic!)
            for cmd in (
                ["read_schematic"],
                ["read_schematic", "--net", "CLOCK-RB6"],
                ["read_pcb"],
                ["read_pcb", "--ref", "U1"],
                ["query_design", "--path", "kicad_pcb", "footprint", "--depth", "1", "--limit", "5"],
                ["get_checks"],
                ["board_summary_md"],
            ):
                p1 = subprocess.run(
                    [sys.executable, SCRIPT_PATH, "--project", pic_pcb, *cmd],
                    capture_output=True, text=True, timeout=90, check=True,
                )
                p2 = subprocess.run(
                    [sys.executable, SCRIPT_PATH, "--project", pic_pcb, *cmd],
                    capture_output=True, text=True, timeout=90, check=True,
                )
                self.assertEqual(p1.stdout, p2.stdout, f"Non-deterministic CLI output for {cmd}")

            # Verify hierarchical leaf net resolution on live pic_programmer
            sch_net = json.loads(subprocess.check_output(
                [sys.executable, SCRIPT_PATH, "--project", pic_pcb, "read_schematic", "--net", "CLOCK-RB6"],
                text=True, timeout=90,
            ))
            self.assertEqual(sch_net["status"], "ok")
            self.assertEqual(sch_net["net"], "/CLOCK-RB6")
            self.assertEqual(sch_net["resolution"], "unambiguous_leaf")
            self.assertGreater(sch_net["pin_count"], 2)

            # Live verify_claims on pic_programmer (confirmed + refuted + unknown)
            pic_claims = [
                {"claim_id": "ok_sch", "type": "schematic_connection", "ref": "U1", "pin": "6", "net": "CLOCK-RB6"},
                {"claim_id": "bad_pin", "type": "schematic_connection", "ref": "U1", "pin": "999", "net": "CLOCK-RB6"},
                {"claim_id": "bad_swap", "type": "schematic_connection", "ref": "U1", "pin": "6", "net": "GND"},
                {"claim_id": "bad_layer", "type": "pcb_layer", "layer": "In1.Cu"},
                {"claim_id": "unk_find", "type": "finding_id", "finding_id": "clearance"},
            ]
            pic_vc = json.loads(subprocess.check_output(
                [sys.executable, SCRIPT_PATH, "--project", pic_pcb, "verify_claims", "--claims", json.dumps(pic_claims)],
                text=True, timeout=90,
            ))
            pic_by = {r["claim_id"]: r["status"] for r in pic_vc["results"]}
            self.assertEqual(pic_by["ok_sch"], "confirmed")
            self.assertEqual(pic_by["bad_pin"], "refuted")
            self.assertEqual(pic_by["bad_swap"], "refuted")
            self.assertEqual(pic_by["bad_layer"], "refuted")
            self.assertEqual(pic_by["unk_find"], "unknown")

            # 2. Stdio JSON-RPC 2.0 MCP session on StickHub covering all 6 tools
            mcp_msgs = [
                {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
                {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "read_schematic", "arguments": {}}},
                {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "read_pcb", "arguments": {}}},
                {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "query_design", "arguments": {"path": ["kicad_pcb", "zone"], "depth": 1, "limit": 5}}},
                {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "get_checks", "arguments": {}}},
                {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "verify_claims", "arguments": {"claims": [
                    {"claim_id": "gnd_pour", "type": "pcb_pour", "net": "GND"},
                    {"claim_id": "fake_part", "type": "part", "ref": "U9999"},
                    {"claim_id": "unk_find", "type": "finding_id", "finding_id": "clearance"},
                ]}}},
                {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "board_summary_md", "arguments": {}}},
            ]
            run1 = self._run_mcp_session(stick_pcb, mcp_msgs)
            run2 = self._run_mcp_session(stick_pcb, mcp_msgs)
            self.assertEqual(run1, run2, "MCP stdio output must be byte-identical across runs")

            by_id = {m["id"]: m["result"] for m in run1}
            self.assertEqual(by_id[3]["structuredContent"]["status"], "ok")
            self.assertGreater(by_id[3]["structuredContent"]["component_count"], 5)
            pcb_ov = by_id[4]["structuredContent"]
            self.assertEqual(pcb_ov["status"], "ok")
            self.assertTrue(pcb_ov["outline"]["complete"])
            self.assertGreater(pcb_ov["outline"]["width_mm"], 10.0)
            self.assertGreater(pcb_ov["counts"]["copper_zones"], 0)
            self.assertGreater(by_id[5]["structuredContent"]["matched_total"], 0)
            self.assertFalse(by_id[6]["structuredContent"]["ran"])
            vc_by = {r["claim_id"]: r["status"] for r in by_id[7]["structuredContent"]["results"]}
            self.assertEqual(vc_by["gnd_pour"], "confirmed")
            self.assertEqual(vc_by["fake_part"], "refuted")
            self.assertEqual(vc_by["unk_find"], "unknown")
            self.assertIn("# Board summary: StickHub", by_id[8]["structuredContent"]["markdown"])

            # 3. Verify strict byte-for-byte immutability of both project folders!
            self.assertEqual(_snapshot_tree(pic_dir), pic_before)
            self.assertEqual(_snapshot_tree(stick_dir), stick_before)


if __name__ == "__main__":
    unittest.main()
