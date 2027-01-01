#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Live KiCad 10.0.8 refill & DRC verification tests for automatic power planes.

Covers:
  1. Synthetic 4-layer .kicad_pcb (F.Cu, In1.Cu, In2.Cu, B.Cu) with 2 oz (0.070 mm) inner planes,
     GND + 3 split power rails (+3V3, +5V, +12V), SMD + THT components, and signal nets:
     exports DSN -> runs `hyperroute --auto-planes --pcb-in ... --pcb-out ... --report ...` ->
     refills zones with KiCad 10.0.8 (`pcbnew.ZONE_FILLER`) -> runs `kicad-cli pcb drc --refill-zones`:
       - 0 new KiCad 10.0.8 DRC violations,
       - 0 unconnected items / 0 starved power pads,
       - all 4 generated zones actually filled with copper in KiCad,
       - 2 oz (70 um) stackup copper thickness recorded in --report JSON.
  2. `--plane-share 2500` + `--plane-solid-nets GND` live KiCad 10.0.8 check verifying
     reduced via count, solid pad connection on GND, 0 DRC, and 0 unconnected items.
  3. Real multi-layer board smoke check (`bench/corpus/krt/rp2350_fpga_eensy_prePlane` or
     `kit-dev-coldfire-xilinx_5213`): `--auto-planes --pcb-in ... --pcb-out ...` through live
     KiCad 10.0.8 zone refill & DRC verifying 0 new DRC violations and filled power planes.

Runs live tests whenever `kicad-cli` and KiCad's `pcbnew` (in-process or via KiCad's bundled
Python on Windows) and `KR_ROUTER` are available; fails instead of skipping when `KR_REQUIRE_LIVE=1`.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
HIDDEN = os.path.join(ROOT, "tools", "hidden.py")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import verify_power_refill as vpr  # noqa: E402

ROUTER = os.environ.get("KR_ROUTER", "")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def _find_kicad_cli():
    exe = shutil.which("kicad-cli")
    if exe:
        return exe
    for cand in (
        r"C:\Program Files\KiCad\10.0\bin\kicad-cli.exe",
        r"C:\Program Files\KiCad\bin\kicad-cli.exe",
    ):
        if os.path.isfile(cand):
            return cand
    return None


def _find_pcbnew_python():
    try:
        import pcbnew  # noqa: F401
        return sys.executable
    except Exception:  # noqa: BLE001
        pass
    for cand in (
        r"C:\Program Files\KiCad\10.0\bin\python.exe",
        r"C:\Program Files\KiCad\bin\python.exe",
    ):
        if os.path.isfile(cand):
            return cand
    return None


KICAD_CLI = _find_kicad_cli()
PCBNEW_PYTHON = _find_pcbnew_python()


def _run(cmd):
    if os.name == "nt" and os.path.isfile(HIDDEN):
        cmd = [sys.executable, HIDDEN] + list(cmd)
    return subprocess.run(cmd, capture_output=True, text=True, check=False)


def _live_missing():
    if not KICAD_CLI:
        return "kicad-cli not found"
    if not PCBNEW_PYTHON:
        return "KiCad pcbnew Python not found"
    if not ROUTER or not os.path.isfile(ROUTER):
        return "KR_ROUTER is not set to a hyperroute binary"
    return None


def _export_dsn_from_pcb(pcb_path, dsn_path):
    code = (
        "import pcbnew, sys\n"
        "b = pcbnew.LoadBoard(sys.argv[1])\n"
        "ok = pcbnew.ExportSpecctraDSN(b, sys.argv[2])\n"
        "assert ok, 'ExportSpecctraDSN failed'\n"
    )
    proc = _run([PCBNEW_PYTHON, "-c", code, pcb_path, dsn_path])
    if proc.returncode != 0:
        raise RuntimeError(f"DSN export failed: {proc.stderr}\n{proc.stdout}")


def _refill_and_inspect_zones(pcb_path, out_pcb_path, strip_tmp_keepouts=False):
    """Load `pcb_path` in KiCad 10, optionally strip temporary graphic keepouts, fill all
    zones with ZONE_FILLER, save `out_pcb_path`, and return zone fill & via summary."""
    code = (
        "import json, pcbnew, sys\n"
        "b = pcbnew.LoadBoard(sys.argv[1])\n"
        "if sys.argv[3] == '1':\n"
        "    for z in list(b.Zones()):\n"
        "        if z.GetZoneName().startswith('kr_tmp_keepout'):\n"
        "            b.Delete(z)\n"
        "filler = pcbnew.ZONE_FILLER(b)\n"
        "ok = filler.Fill(b.Zones())\n"
        "assert ok, 'ZONE_FILLER.Fill failed'\n"
        "pcbnew.SaveBoard(sys.argv[2], b)\n"
        "info = []\n"
        "for z in b.Zones():\n"
        "    if z.GetIsRuleArea():\n"
        "        continue\n"
        "    polys = z.GetFilledPolysList(z.GetLayer())\n"
        "    info.append({\n"
        "        'net': z.GetNetname(),\n"
        "        'layer': b.GetLayerName(z.GetLayer()),\n"
        "        'filled_outlines': polys.OutlineCount(),\n"
        "        'filled_area_mm2': round(polys.Area() / 1e12, 3),\n"
        "        'pad_connection': int(z.GetPadConnection()),\n"
        "    })\n"
        "print(json.dumps({'zones': info, 'vias': sum(1 for t in b.GetTracks() if t.GetClass() == 'PCB_VIA')}))\n"
    )
    proc = _run([PCBNEW_PYTHON, "-c", code, pcb_path, out_pcb_path, "1" if strip_tmp_keepouts else "0"])
    if proc.returncode != 0:
        raise RuntimeError(f"ZONE_FILLER failed: {proc.stderr}\n{proc.stdout}")
    return json.loads(proc.stdout.strip().splitlines()[-1])


def _run_kicad_drc(pcb_path, report_path):
    proc = _run([
        KICAD_CLI, "pcb", "drc",
        "--refill-zones",
        "--severity-all",
        "--format", "json",
        "--output", report_path,
        pcb_path,
    ])
    if not os.path.isfile(report_path):
        raise RuntimeError(f"kicad-cli drc produced no report: rc={proc.returncode}\n{proc.stderr}\n{proc.stdout}")
    with open(report_path, encoding="utf-8") as f:
        return json.load(f)


def _drc_error_keys(drc_json):
    """Extract comparable (type, severity, description) tuples for DRC errors."""
    out = []
    for v in drc_json.get("violations", []):
        if v.get("severity") == "error":
            out.append((v.get("type", ""), v.get("description", "")))
    return out


def _make_synthetic_4layer_kicad_pcb(path, dense_gnd_cluster=False):
    """Create a realistic KiCad 10 4-layer board with 2 oz (0.070 mm) inner planes,
    GND + 3 split power rails (+3V3, +5V, +12V), SMD + THT pads, and signal nets."""
    nets = [
        (0, ""),
        (1, "GND"),
        (2, "+3V3"),
        (3, "+5V"),
        (4, "+12V"),
        (5, "SIG_A"),
        (6, "SIG_B"),
        (7, "SIG_C"),
        (8, "SIG_D"),
    ]
    net_id = {name: i for i, name in nets}

    def smd_fp(ref, x, y, net_name):
        nid = net_id[net_name]
        return f"""\t(footprint "Test:Pad_SMD"
\t\t(layer "F.Cu")
\t\t(at {x:.3f} {y:.3f})
\t\t(property "Reference" "{ref}" (at 0 -1.5 0) (layer "F.SilkS") (effects (font (size 0.8 0.8) (thickness 0.15))))
\t\t(property "Value" "PAD" (at 0 1.5 0) (layer "F.Fab") (effects (font (size 0.8 0.8) (thickness 0.15))))
\t\t(pad "1" smd rect (at 0 0) (size 0.8 1.0) (layers "F.Cu" "F.Mask") (net {nid} "{net_name}"))
\t)"""

    def tht_fp(ref, x, y, net_name):
        nid = net_id[net_name]
        return f"""\t(footprint "Test:Pad_THT"
\t\t(layer "F.Cu")
\t\t(at {x:.3f} {y:.3f})
\t\t(property "Reference" "{ref}" (at 0 -1.8 0) (layer "F.SilkS") (effects (font (size 0.8 0.8) (thickness 0.15))))
\t\t(property "Value" "THT" (at 0 1.8 0) (layer "F.Fab") (effects (font (size 0.8 0.8) (thickness 0.15))))
\t\t(pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net {nid} "{net_name}"))
\t)"""

    def smd2_fp(ref, x, y, net1, net2):
        n1, n2 = net_id[net1], net_id[net2]
        return f"""\t(footprint "Test:R_0805"
\t\t(layer "F.Cu")
\t\t(at {x:.3f} {y:.3f})
\t\t(property "Reference" "{ref}" (at 0 -1.5 0) (layer "F.SilkS") (effects (font (size 0.8 0.8) (thickness 0.15))))
\t\t(property "Value" "10k" (at 0 1.5 0) (layer "F.Fab") (effects (font (size 0.8 0.8) (thickness 0.15))))
\t\t(pad "1" smd rect (at -1.0 0) (size 0.8 1.0) (layers "F.Cu" "F.Mask") (net {n1} "{net1}"))
\t\t(pad "2" smd rect (at 1.0 0) (size 0.8 1.0) (layers "F.Cu" "F.Mask") (net {n2} "{net2}"))
\t)"""

    fps = [
        # GND: 3 THT pads + SMD pads
        tht_fp("G1", 6.0, 6.0, "GND"),
        tht_fp("G2", 24.0, 6.0, "GND"),
        tht_fp("G3", 42.0, 6.0, "GND"),
        smd_fp("G4", 12.0, 18.0, "GND"),
        smd_fp("G5", 36.0, 18.0, "GND"),
        # +3V3 left region
        smd_fp("P3A", 6.0, 12.0, "+3V3"),
        smd_fp("P3B", 10.0, 12.0, "+3V3"),
        tht_fp("P3C", 8.0, 16.0, "+3V3"),
        # +5V center region
        smd_fp("P5A", 22.0, 12.0, "+5V"),
        smd_fp("P5B", 26.0, 12.0, "+5V"),
        tht_fp("P5C", 24.0, 16.0, "+5V"),
        # +12V right region
        smd_fp("P12A", 38.0, 12.0, "+12V"),
        smd_fp("P12B", 42.0, 12.0, "+12V"),
        tht_fp("P12C", 40.0, 16.0, "+12V"),
        # Signal nets crossing the board
        smd2_fp("S1", 15.0, 8.0, "SIG_A", "SIG_B"),
        smd2_fp("S2", 33.0, 8.0, "SIG_A", "SIG_B"),
        smd2_fp("S3", 15.0, 15.0, "SIG_C", "SIG_D"),
        smd2_fp("S4", 33.0, 15.0, "SIG_C", "SIG_D"),
    ]
    if dense_gnd_cluster:
        # Tight cluster of 4 +3V3 SMD pads spaced 1.6 mm apart so --plane-share 2500 merges vias.
        fps.extend([
            smd_fp("C1", 6.0, 19.0, "+3V3"),
            smd_fp("C2", 7.6, 19.0, "+3V3"),
            smd_fp("C3", 6.0, 20.6, "+3V3"),
            smd_fp("C4", 7.6, 20.6, "+3V3"),
        ])

    net_lines = "\n".join(f'\t(net {i} "{name}")' for i, name in nets)
    fp_lines = "\n".join(fps)
    content = f"""(kicad_pcb
\t(version 20240108)
\t(generator "pcbnew")
\t(generator_version "10.0")
\t(general
\t\t(thickness 1.6)
\t)
\t(paper "A4")
\t(layers
\t\t(0 "F.Cu" signal)
\t\t(4 "In1.Cu" signal)
\t\t(6 "In2.Cu" signal)
\t\t(2 "B.Cu" signal)
\t\t(36 "B.SilkS" user "B.Silkscreen")
\t\t(37 "F.SilkS" user "F.Silkscreen")
\t\t(38 "B.Mask" user)
\t\t(39 "F.Mask" user)
\t\t(44 "Edge.Cuts" user)
\t\t(48 "B.Fab" user)
\t\t(49 "F.Fab" user)
\t)
\t(setup
\t\t(stackup
\t\t\t(layer "F.Cu" (type "copper") (thickness 0.035))
\t\t\t(layer "dielectric 1" (type "prepreg") (thickness 0.2) (epsilon_r 4.5))
\t\t\t(layer "In1.Cu" (type "copper") (thickness 0.070))
\t\t\t(layer "dielectric 2" (type "core") (thickness 1.0) (epsilon_r 4.5))
\t\t\t(layer "In2.Cu" (type "copper") (thickness 0.070))
\t\t\t(layer "dielectric 3" (type "prepreg") (thickness 0.2) (epsilon_r 4.5))
\t\t\t(layer "B.Cu" (type "copper") (thickness 0.035))
\t\t)
\t\t(pad_to_mask_clearance 0.05)
\t)
{net_lines}
\t(gr_rect (start 0 0) (end 48 24) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
{fp_lines}
\t(embedded_fonts no)
)
"""
    with open(path, "w", encoding="utf-8") as f:
        f.write(content)


def _power_guard_board(layers):
    """A direct track must cross a keepout on each signal layer."""
    extra = '(8 "In3.Cu" signal) (10 "In4.Cu" signal)' if layers == 6 else ''
    s = f"""(kicad_pcb (version 20260206) (generator "pcbnew")
    (general (thickness 1.6))
    (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" power) {extra}
    (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user))
    (gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
    """
    for k, net in enumerate(["GND", "DATA", "+3V3"]):
        for i, x in enumerate([5, 25]):
            s += f"""(footprint "" (layer "F.Cu") (at {x} {5+5*k})
            (property "Reference" "J{1+2*k+i}" (at 0 -2) (layer "F.SilkS") (hide yes))
            (attr through_hole board_only exclude_from_bom exclude_from_pos_files)
            (pad "1" thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.8) (layers "*.Cu" "*.Mask") (net "{net}")))"""
    for i, net in enumerate(['GND', '+3V3']):
        s += f"""(zone (net "{net}") (layer "In{i+1}.Cu") (hatch edge 0.5)
        (connect_pads yes (clearance 0.25)) (min_thickness 0.25)
        (fill yes (thermal_gap 0.4) (thermal_bridge_width 0.4))
        (polygon (pts (xy 1 1) (xy 29 1) (xy 29 19) (xy 1 19))))"""
    for layer in ['F', 'B'] + (['In3', 'In4'] if layers == 6 else []):
        s += f"""(zone (net "") (layer "{layer}.Cu") (hatch edge 0.5)
        (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (footprints allowed) (copperpour allowed))
        (polygon (pts (xy 14 1) (xy 16 1) (xy 16 17) (xy 14 17))))"""
    return s + ')'


class PowerPlanesLiveTests(unittest.TestCase):
    def _require_live(self):
        missing = _live_missing()
        if missing:
            if REQUIRE_LIVE:
                self.fail(f"KR_REQUIRE_LIVE=1 but live prerequisites missing: {missing}")
            self.skipTest(missing)

    def test_declared_power_layers_and_exact_grant(self):
        self._require_live()
        for layers, outer in ((4, False), (6, False), (4, True)):
            with self.subTest(layers=layers, outer=outer), tempfile.TemporaryDirectory() as folder:
                root = Path(folder)
                source = root / "input.kicad_pcb"
                text = _power_guard_board(layers)
                if outer:
                    text = text.replace('(0 "F.Cu" signal)', '(0 "F.Cu" power)')
                source.write_text(text, encoding="utf-8")
                board = root / "board.kicad_pcb"
                # Let KiCad assign the item IDs once, before the two worker counts.
                _refill_and_inspect_zones(str(source), str(board))
                self.assertEqual(board.read_text(encoding="utf-8").count(" power)"), 3 if outer else 2)
                plan = root / "plan.json"
                plan.write_text(json.dumps({
                    "schema_version": 1, "protect_outer_power_layers": outer,
                    "power_layer_allowlist": ["DATA:F.Cu" if outer else "DATA:In2.Cu"],
                    "stages": [{"stage": "route"}, {"stage": "verify"}],
                }), encoding="utf-8")
                for mode in (("default", "protect", "grant") if outer else ("default", "grant")):
                    runs = []
                    for threads in (1, 4):
                        output = root / f"out-{mode}-{threads}.kicad_pcb"
                        report = output.with_suffix(".json")
                        cmd = [ROUTER, "--pcb-in", str(board), "--pcb-out", str(output),
                               "--threads", str(threads), "--report", str(report)]
                        if mode == "protect":
                            cmd.append("--protect-outer-power-layers")
                        elif mode == "grant":
                            cmd.extend(["--plan", str(plan)])
                        proc = _run(cmd)
                        self.assertEqual(proc.returncode, 0, proc.stderr)
                        result = json.loads(report.read_text(encoding="utf-8"))
                        self.assertEqual(result["connections_routed"], 3)
                        self.assertEqual(result["verifier_violations"], [])
                        notes = [line for line in result["notes"] if "power layer" in line]
                        self.assertEqual(len(notes), 3 if outer else 2)
                        if outer:
                            self.assertIn("F.Cu", notes[0])
                            self.assertEqual("--protect-outer-power-layers" in notes[0], mode == "default")
                        self.assertIn("In1.Cu", notes[-2])
                        self.assertIn("In2.Cu", notes[-1])
                        runs.append((output.read_bytes(), notes, result["expansions"]))
                        inspect = _run([PCBNEW_PYTHON, "-c", """
import json, pcbnew, sys
board = pcbnew.LoadBoard(sys.argv[1])
print(json.dumps(sorted(set((t.GetNetname(), board.GetLayerName(t.GetLayer()))
                            for t in board.GetTracks() if t.GetClass() != 'PCB_VIA'))))
""", str(output)])
                        self.assertEqual(inspect.returncode, 0, inspect.stderr)
                        tracks = json.loads(inspect.stdout.strip().splitlines()[-1])
                        self.assertIn(["GND", "In1.Cu"], tracks)
                        self.assertIn(["+3V3", "In2.Cu"], tracks)
                        self.assertNotIn(["DATA", "In1.Cu"], tracks)
                        self.assertEqual(["DATA", "In2.Cu"] in tracks, not outer and mode == "grant")
                        if outer:
                            self.assertEqual(["DATA", "F.Cu"] in tracks, mode != "protect")
                        drc = _run_kicad_drc(str(output), str(root / "drc.json"))
                        self.assertEqual(drc["violations"], [])
                        self.assertEqual(drc["unconnected_items"], [])
                    self.assertEqual(runs[0], runs[1])

    def test_synthetic_4layer_auto_planes_kicad_refill_and_zero_drc(self):
        self._require_live()
        with tempfile.TemporaryDirectory(prefix="hr_planes_syn_") as d:
            pcb_in = os.path.join(d, "syn4.kicad_pcb")
            dsn = os.path.join(d, "syn4.dsn")
            ses = os.path.join(d, "syn4.ses")
            pcb_out = os.path.join(d, "syn4.routed.kicad_pcb")
            pcb_filled = os.path.join(d, "syn4.filled.kicad_pcb")
            rep_path = os.path.join(d, "syn4.report.json")
            drc_base_path = os.path.join(d, "drc_base.json")
            drc_out_path = os.path.join(d, "drc_out.json")

            _make_synthetic_4layer_kicad_pcb(pcb_in)
            _export_dsn_from_pcb(pcb_in, dsn)
            drc_base = _run_kicad_drc(pcb_in, drc_base_path)

            proc = _run([
                ROUTER,
                "--input", dsn,
                "--output", ses,
                "--auto-planes",
                "--pcb-in", pcb_in,
                "--pcb-out", pcb_out,
                "--report", rep_path,
                "--threads", "1",
            ])
            self.assertEqual(proc.returncode, 0, f"hyperroute failed:\n{proc.stdout}\n{proc.stderr}")
            self.assertTrue(os.path.isfile(pcb_out))

            with open(rep_path, encoding="utf-8") as f:
                rep = json.load(f)
            pp = rep["power_planes"]
            self.assertTrue(pp["enabled"])
            self.assertEqual(len(pp["zones"]), 4)
            by_net = {z["net"]: z for z in pp["zones"]}
            self.assertEqual(by_net["GND"]["layer"], "In1.Cu")
            self.assertEqual(by_net["GND"]["topology"], "whole")
            self.assertAlmostEqual(by_net["GND"]["copper_thickness_um"], 70.0, places=2)
            self.assertEqual(by_net["GND"]["copper_thickness_source"], "stackup")
            for rail in ("+3V3", "+5V", "+12V"):
                self.assertEqual(by_net[rail]["layer"], "In2.Cu")
                self.assertEqual(by_net[rail]["topology"], "split")
                self.assertAlmostEqual(by_net[rail]["copper_thickness_um"], 70.0, places=2)
                self.assertEqual(by_net[rail]["copper_thickness_source"], "stackup")

            # Refill in KiCad 10.0.8 and verify all 4 zones actually filled with copper!
            fill_info = _refill_and_inspect_zones(pcb_out, pcb_filled)
            self.assertEqual(len(fill_info["zones"]), 4)
            for z in fill_info["zones"]:
                self.assertGreater(z["filled_outlines"], 0, f"zone {z} did not fill in KiCad 10")
                self.assertGreater(z["filled_area_mm2"], 5.0, f"zone {z} has tiny filled area")

            # Run KiCad 10.0.8 DRC with --refill-zones: 0 new violations & 0 unconnected items!
            drc_out = _run_kicad_drc(pcb_filled, drc_out_path)
            base_errs = _drc_error_keys(drc_base)
            out_errs = _drc_error_keys(drc_out)
            self.assertEqual(len(out_errs), len(base_errs), f"new DRC errors: {out_errs}")
            self.assertEqual(drc_out.get("unconnected_items", []), [],
                             f"unconnected items left after refill: {drc_out.get('unconnected_items')}")

    def test_plan_limits_one_rail_per_layer_after_refill(self):
        self._require_live()
        with tempfile.TemporaryDirectory(prefix="hr_single_rail_") as folder:
            board = os.path.join(folder, "input.kicad_pcb")
            dsn = os.path.join(folder, "input.dsn")
            output = os.path.join(folder, "output.kicad_pcb")
            filled = os.path.join(folder, "filled.kicad_pcb")
            report = os.path.join(folder, "report.json")
            plan = os.path.join(folder, "plan.json")
            _make_synthetic_4layer_kicad_pcb(board)
            _export_dsn_from_pcb(board, dsn)
            with open(plan, "w", encoding="utf-8") as file:
                json.dump({"schema_version": 1, "stages": [
                    {"id": "planes", "stage": "auto_planes",
                     "params": {"auto_detect": True, "allow_split_planes": False,
                                "solid_nets": ["GND", "+12V"]}},
                    {"id": "route", "stage": "route", "params": {"wide_batch": False}},
                    {"id": "verify", "stage": "verify", "params": {}},
                ]}, file)
            proc = _run([
                ROUTER, "--input", dsn, "--output", os.path.join(folder, "board.ses"),
                "--pcb-in", board, "--pcb-out", output, "--plan", plan, "--report", report,
                "--self-check", "--yield-stop-exp", "0", "--threads", "1",
            ])
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            with open(report, encoding="utf-8") as file:
                data = json.load(file)
            self.assertEqual(data["self_check"]["failures"], 0)
            self.assertGreater(data["self_check"]["runs"], 0)
            self.assertEqual(data["yield_stop_exp"], 0)
            zones = data["power_planes"]["zones"]
            self.assertEqual(len(zones), 2)
            self.assertEqual({zone["layer"] for zone in zones}, {"In1.Cu", "In2.Cu"})
            self.assertTrue(all(zone["topology"] == "whole" for zone in zones))
            self.assertEqual(len(_refill_and_inspect_zones(output, filled)["zones"]), 2)
            drc = _run_kicad_drc(filled, os.path.join(folder, "drc.json"))
            self.assertFalse(_drc_error_keys(drc))
            self.assertEqual(drc["unconnected_items"], [])

    def test_synthetic_4layer_plane_share_and_solid_nets_live(self):
        self._require_live()
        with tempfile.TemporaryDirectory(prefix="hr_planes_share_") as d:
            pcb_in = os.path.join(d, "share4.kicad_pcb")
            dsn = os.path.join(d, "share4.dsn")
            _make_synthetic_4layer_kicad_pcb(pcb_in, dense_gnd_cluster=True)
            _export_dsn_from_pcb(pcb_in, dsn)

            def run_arm(tag, extra_args):
                ses = os.path.join(d, f"{tag}.ses")
                pcb_out = os.path.join(d, f"{tag}.routed.kicad_pcb")
                pcb_filled = os.path.join(d, f"{tag}.filled.kicad_pcb")
                drc_json = os.path.join(d, f"{tag}.drc.json")
                proc = _run([
                    ROUTER, "--input", dsn, "--output", ses,
                    "--auto-planes", "--pcb-in", pcb_in, "--pcb-out", pcb_out,
                    "--threads", "1",
                ] + extra_args)
                self.assertEqual(proc.returncode, 0, f"{tag} failed:\n{proc.stdout}\n{proc.stderr}")
                fill = _refill_and_inspect_zones(pcb_out, pcb_filled)
                drc = _run_kicad_drc(pcb_filled, drc_json)
                self.assertEqual(_drc_error_keys(drc), [], f"{tag} DRC errors: {drc.get('violations')}")
                self.assertEqual(drc.get("unconnected_items", []), [], f"{tag} unconnected items")
                return fill

            ded = run_arm("ded", [])
            shr = run_arm("shr", ["--plane-share", "2500", "--plane-solid-nets", "GND"])
            self.assertLess(shr["vias"], ded["vias"], f"expected --plane-share to reduce vias ({shr['vias']} vs {ded['vias']})")
            gnd_z = [z for z in shr["zones"] if z["net"] == "GND"]
            self.assertEqual(len(gnd_z), 1)
            self.assertEqual(gnd_z[0]["pad_connection"], 2)  # ZONE_CONNECTION_FULL (solid)

    def test_real_multilayer_board_smoke_zero_new_drc(self):
        self._require_live()
        cand_boards = [
            r"C:\Program Files\KiCad\10.0\share\kicad\demos\kit-dev-coldfire-xilinx_5213\kit-dev-coldfire-xilinx_5213.kicad_pcb",
            "/usr/share/kicad/demos/kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213.kicad_pcb",
            os.path.join(ROOT, "bench", "corpus", "krt", "glasgow_revC.kicad_pcb"),
        ]
        board_path = next((p for p in cand_boards if os.path.isfile(p)), None)
        if not board_path:
            self.skipTest("no real 4-layer board found for smoke test")

        with tempfile.TemporaryDirectory(prefix="hr_planes_real_") as d:
            prep_dir = os.path.join(d, "prep")
            os.makedirs(prep_dir, exist_ok=True)
            # Strip existing tracks/vias/zones cleanly via kicad_roundtrip.py prepare
            proc_prep = _run([
                PCBNEW_PYTHON,
                os.path.join(ROOT, "tools", "kicad_roundtrip.py"),
                "prepare", board_path, prep_dir,
            ])
            self.assertEqual(proc_prep.returncode, 0, f"prepare failed:\n{proc_prep.stdout}\n{proc_prep.stderr}")
            stem = os.path.splitext(os.path.basename(board_path))[0]
            stripped_pcb = os.path.join(prep_dir, f"{stem}.kicad_pcb")
            dsn = os.path.join(prep_dir, f"{stem}.dsn")
            self.assertTrue(os.path.isfile(stripped_pcb))
            self.assertTrue(os.path.isfile(dsn))

            # Read project design rules (edge/hole/min clearance) from companion .kicad_pro.
            r_rules = _run([
                PCBNEW_PYTHON, "-c",
                f"import sys, json; sys.path.insert(0, {os.path.join(ROOT, 'tools')!r}); "
                "import kicad_roundtrip as kr; print(json.dumps(kr.project_rules(sys.argv[1])))",
                board_path,
            ])
            extra_rules = []
            if r_rules.returncode == 0 and r_rules.stdout.strip():
                extra_rules = json.loads(r_rules.stdout.strip().splitlines()[-1])

            drc_base = _run_kicad_drc(stripped_pcb, os.path.join(d, "drc_base.json"))
            base_err_set = _drc_error_keys(drc_base)
            base_unconn = len(drc_base.get("unconnected_items", []))

            ses = os.path.join(d, f"{stem}.ses")
            pcb_out = os.path.join(prep_dir, f"{stem}.planes.kicad_pcb")
            pcb_filled = os.path.join(prep_dir, f"{stem}.filled.kicad_pcb")
            rep_path = os.path.join(d, f"{stem}.report.json")
            # Copy companion project & custom rules files next to pcb_filled so KiCad DRC uses
            # the board's real design rules rather than KiCad's generic 0.2 mm fallback.
            for ext in (".kicad_pro", ".kicad_dru"):
                src_aux = os.path.join(prep_dir, stem + ext)
                if os.path.isfile(src_aux):
                    shutil.copy2(src_aux, os.path.join(prep_dir, f"{stem}.planes" + ext))
                    shutil.copy2(src_aux, os.path.join(prep_dir, f"{stem}.filled" + ext))

            proc = _run([
                ROUTER, "--input", dsn, "--output", ses,
                "--auto-planes", "--pcb-in", stripped_pcb, "--pcb-out", pcb_out,
                "--report", rep_path, "--time-limit-s", "25",
            ] + extra_rules)
            self.assertIn(proc.returncode, (0, 2), f"hyperroute failed:\n{proc.stdout}\n{proc.stderr}")

            fill_info = _refill_and_inspect_zones(pcb_out, pcb_filled, strip_tmp_keepouts=True)
            self.assertGreater(len(fill_info["zones"]), 0, "expected generated power planes on real 4-layer board")
            for z in fill_info["zones"]:
                self.assertGreater(z["filled_outlines"], 0, f"real-board zone {z} failed to fill")

            drc_out = _run_kicad_drc(pcb_filled, os.path.join(d, "drc_out.json"))
            out_err_set = _drc_error_keys(drc_out)
            # Zero new DRC error violations relative to the stripped board!
            from collections import Counter
            new_errs = Counter(out_err_set) - Counter(base_err_set)
            self.assertEqual(sum(new_errs.values()), 0, f"new DRC errors on {stem}: {dict(new_errs)}")
            out_unconn = len(drc_out.get("unconnected_items", []))
            self.assertLess(out_unconn, base_unconn, f"expected fewer unconnected items ({out_unconn} vs {base_unconn})")

            # Also run pure-Python verify_power_refill.py against the real board with baseline DRC diff!
            vpr_rep = vpr.audit_refilled_board(
                pcb_filled,
                baseline_drc_path=os.path.join(d, "drc_base.json"),
                kicad_cli=KICAD_CLI,
            )
            self.assertEqual(vpr_rep["summary"]["new_drc_errors"], 0, f"verify_power_refill new DRC on {stem}: {vpr_rep}")
            self.assertGreater(vpr_rep["summary"]["zone_count"], 0)
            self.assertEqual(vpr_rep["summary"]["unfilled_zones"], 0)

    def test_live_2oz_vs_1oz_capacity_audit_and_undersized_track_failure(self):
        self._require_live()
        with tempfile.TemporaryDirectory(prefix="hr_w5_cap_") as d:
            # 1. Synthetic 4L 2 oz inner planes + 1 oz outer layers routed with --auto-planes --net-current
            pcb_in = os.path.join(d, "cap4.kicad_pcb")
            dsn = os.path.join(d, "cap4.dsn")
            ses = os.path.join(d, "cap4.ses")
            pcb_out = os.path.join(d, "cap4.routed.kicad_pcb")
            pcb_filled = os.path.join(d, "cap4.filled.kicad_pcb")
            _make_synthetic_4layer_kicad_pcb(pcb_in)
            _export_dsn_from_pcb(pcb_in, dsn)

            proc = _run([
                ROUTER, "--input", dsn, "--output", ses,
                "--auto-planes",
                "--plane-solid-nets", "GND,+5V",
                "--net-current", "+5V:3.0A",
                "--net-current", "GND:3.0A",
                "--pcb-in", pcb_in, "--pcb-out", pcb_out,
                "--threads", "1",
            ])
            self.assertEqual(proc.returncode, 0, f"hyperroute failed:\n{proc.stdout}\n{proc.stderr}")

            # Refill and audit via verify_power_refill.py (pure Python + kicad-cli --refill-zones --save-board, zero pcbnew!)
            rep_2oz = vpr.audit_refilled_board(
                pcb_out,
                net_currents={
                    "+5V": {"net": "+5V", "current_a": 3.0, "temp_rise_c": 10.0},
                    "GND": {"net": "GND", "current_a": 3.0, "temp_rise_c": 10.0},
                },
                filled_out=pcb_filled,
                kicad_cli=KICAD_CLI,
            )
            self.assertEqual(rep_2oz["summary"]["new_drc_errors"], 0, rep_2oz)
            self.assertEqual(rep_2oz["summary"]["unconnected_items"], 0, rep_2oz)
            self.assertEqual(rep_2oz["summary"]["isolated_pads"], 0, rep_2oz)
            self.assertEqual(rep_2oz["summary"]["starved_thermals"], 0, rep_2oz)
            self.assertAlmostEqual(rep_2oz["stackup"]["copper_thickness_um"]["In1.Cu"], 70.0, places=1)
            self.assertEqual(rep_2oz["stackup"]["thickness_source"]["In1.Cu"], "stackup")

            # 2. Construct a 2 oz vs 1 oz trace board with an intentionally under-sized 0.2 mm track carrying 5.0 A!
            def make_trace_board(path, copper_mm, track_w_mm):
                content = f"""(kicad_pcb
\t(version 20240108)
\t(generator "pcbnew")
\t(generator_version "10.0")
\t(general (thickness 1.6))
\t(paper "A4")
\t(layers
\t\t(0 "F.Cu" signal)
\t\t(2 "B.Cu" signal)
\t\t(44 "Edge.Cuts" user)
\t)
\t(setup
\t\t(stackup
\t\t\t(layer "F.Cu" (type "copper") (thickness {copper_mm:.4f}))
\t\t\t(layer "dielectric 1" (type "core") (thickness 1.5) (epsilon_r 4.5))
\t\t\t(layer "B.Cu" (type "copper") (thickness {copper_mm:.4f}))
\t\t)
\t)
\t(net 0 "")
\t(net 1 "+5V")
\t(gr_rect (start 0 0) (end 30 15) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
\t(footprint "Test:Pad" (layer "F.Cu") (at 5 7.5)
\t\t(property "Reference" "J1")
\t\t(pad "1" smd rect (at 0 0) (size 2.0 2.0) (layers "F.Cu") (net 1 "+5V"))
\t)
\t(footprint "Test:Pad" (layer "F.Cu") (at 25 7.5)
\t\t(property "Reference" "U1")
\t\t(pad "1" smd rect (at 0 0) (size 2.0 2.0) (layers "F.Cu") (net 1 "+5V"))
\t)
\t(segment (start 5 7.5) (end 25 7.5) (width {track_w_mm:.3f}) (layer "F.Cu") (net 1))
\t(embedded_fonts no)
)
"""
                with open(path, "w", encoding="utf-8") as f:
                    f.write(content)

            # 0.2 mm track carrying 5.0 A on 1 oz -> MUST FAIL capacity audit!
            pcb_under = os.path.join(d, "undersized.kicad_pcb")
            make_trace_board(pcb_under, 0.035, 0.20)
            rep_under = vpr.audit_refilled_board(
                pcb_under,
                net_currents={"+5V": {"net": "+5V", "current_a": 5.0, "temp_rise_c": 10.0}},
                kicad_cli=KICAD_CLI,
            )
            self.assertFalse(rep_under["pass"], rep_under)
            self.assertGreaterEqual(rep_under["summary"]["capacity_failures"], 1)
            p5_under = next(n for n in rep_under["nets"] if n["net"] == "+5V")
            self.assertEqual(p5_under["status"], "fail")
            self.assertEqual(p5_under["bottleneck"]["kind"], "track")
            self.assertLess(p5_under["ampacity_margin"], 1.0)

            # Same 1.6 mm track carrying 3.0 A: PASSES on 2 oz (70 um), FAILS on 1 oz (35 um)!
            pcb_2oz_tr = os.path.join(d, "track_2oz.kicad_pcb")
            pcb_1oz_tr = os.path.join(d, "track_1oz.kicad_pcb")
            make_trace_board(pcb_2oz_tr, 0.070, 1.60)
            make_trace_board(pcb_1oz_tr, 0.035, 1.60)
            r_2oz = vpr.audit_refilled_board(
                pcb_2oz_tr,
                net_currents={"+5V": {"net": "+5V", "current_a": 3.0, "temp_rise_c": 10.0}},
                kicad_cli=KICAD_CLI,
            )
            r_1oz = vpr.audit_refilled_board(
                pcb_1oz_tr,
                net_currents={"+5V": {"net": "+5V", "current_a": 3.0, "temp_rise_c": 10.0}},
                kicad_cli=KICAD_CLI,
            )
            self.assertTrue(r_2oz["pass"], r_2oz)
            self.assertFalse(r_1oz["pass"], r_1oz)
            self.assertGreater(r_2oz["nets"][0]["ampacity_margin"], 1.0)
            self.assertLess(r_1oz["nets"][0]["ampacity_margin"], 1.0)

    def test_live_starved_thermal_reproduction_and_automatic_recovery(self):
        self._require_live()
        with tempfile.TemporaryDirectory(prefix="hr_w5_starved_") as d:
            # Construct a KiCad 10 4-layer board where PTH GND pad G_STARVED on In1.Cu is surrounded
            # on 3 sides (West, North, South) by close foreign keepout/pads so only 1 thermal spoke
            # can form (triggering BOTH geometric spoke count < 2 AND KiCad starved_thermal DRC!).
            pcb_path = os.path.join(d, "starved.kicad_pcb")
            fixed_path = os.path.join(d, "starved.fixed.kicad_pcb")
            content = """(kicad_pcb
\t(version 20240108)
\t(generator "pcbnew")
\t(generator_version "10.0")
\t(general (thickness 1.6))
\t(paper "A4")
\t(layers
\t\t(0 "F.Cu" signal)
\t\t(4 "In1.Cu" signal)
\t\t(6 "In2.Cu" signal)
\t\t(2 "B.Cu" signal)
\t\t(44 "Edge.Cuts" user)
\t)
\t(setup
\t\t(stackup
\t\t\t(layer "F.Cu" (type "copper") (thickness 0.035))
\t\t\t(layer "dielectric 1" (type "prepreg") (thickness 0.2) (epsilon_r 4.5))
\t\t\t(layer "In1.Cu" (type "copper") (thickness 0.035))
\t\t\t(layer "dielectric 2" (type "core") (thickness 1.0) (epsilon_r 4.5))
\t\t\t(layer "In2.Cu" (type "copper") (thickness 0.035))
\t\t\t(layer "dielectric 3" (type "prepreg") (thickness 0.2) (epsilon_r 4.5))
\t\t\t(layer "B.Cu" (type "copper") (thickness 0.035))
\t\t)
\t)
\t(net 0 "")
\t(net 1 "GND")
\t(net 2 "SIG1")
\t(net 3 "SIG2")
\t(net 4 "SIG3")
\t(gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
\t(footprint "Test:THT" (layer "F.Cu") (at 6 10)
\t\t(property "Reference" "G_OK")
\t\t(pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "GND"))
\t)
\t(footprint "Test:THT" (layer "F.Cu") (at 18 10)
\t\t(property "Reference" "G_STARVED")
\t\t(pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "GND"))
\t)
\t(footprint "Test:Block" (layer "F.Cu") (at 16.65 8.65)
\t\t(property "Reference" "B1")
\t\t(pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.7) (layers "*.Cu") (net 2 "SIG1"))
\t)
\t(footprint "Test:Block" (layer "F.Cu") (at 16.65 11.35)
\t\t(property "Reference" "B2")
\t\t(pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.7) (layers "*.Cu") (net 3 "SIG2"))
\t)
\t(footprint "Test:Block" (layer "F.Cu") (at 19.35 8.65)
\t\t(property "Reference" "B3")
\t\t(pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.7) (layers "*.Cu") (net 4 "SIG3"))
\t)
\t(zone (net 1) (net_name "GND") (layer "In1.Cu") (name "gnd_plane")
\t\t(hatch edge 0.5)
\t\t(connect_pads (clearance 0.25))
\t\t(min_thickness 0.2)
\t\t(fill (thermal_gap 0.35) (thermal_bridge_width 0.35))
\t\t(polygon (pts (xy 1 1) (xy 29 1) (xy 29 19) (xy 1 19)))
\t)
\t(embedded_fonts no)
)
"""
            with open(pcb_path, "w", encoding="utf-8") as f:
                f.write(content)

            # 1. Audit WITHOUT recovery -> MUST catch G_STARVED as starved thermal (< 2 spokes)!
            rep_bad = vpr.audit_refilled_board(pcb_path, kicad_cli=KICAD_CLI)
            self.assertFalse(rep_bad["pass"], rep_bad)
            self.assertGreaterEqual(rep_bad["summary"]["starved_thermals"], 1, rep_bad)
            starved_refs = [st["ref"] for st in rep_bad["starved_thermals"]]
            self.assertIn("G_STARVED", starved_refs)

            # 2. Re-run WITH --fix-starved-thermals -> MUST eliminate starved thermal & pass KiCad 10.0.8 DRC!
            rep_fixed = vpr.audit_refilled_board(
                pcb_path,
                fix_starved_thermals=True,
                filled_out=fixed_path,
                kicad_cli=KICAD_CLI,
            )
            self.assertTrue(rep_fixed["recovery"]["applied"], rep_fixed)
            self.assertGreaterEqual(rep_fixed["recovery"]["starved_before"], 1)
            self.assertEqual(rep_fixed["recovery"]["starved_after"], 0, rep_fixed)
            self.assertEqual(rep_fixed["summary"]["starved_thermals"], 0, rep_fixed)
            self.assertEqual(rep_fixed["summary"]["new_drc_errors"], 0, rep_fixed)
            self.assertEqual(rep_fixed["summary"]["unconnected_items"], 0, rep_fixed)
            self.assertTrue(rep_fixed["pass"], rep_fixed)
            self.assertTrue(os.path.isfile(fixed_path))


class VerifyPowerRefillUnitTests(unittest.TestCase):
    """Pure-Python offline unit tests for tools/verify_power_refill.py (coverage & edge cases)."""

    def test_current_spec_and_file_parsers(self):
        p1 = vpr.parse_net_current_spec("+5V:3.0A")
        self.assertEqual(p1["net"], "+5V")
        self.assertAlmostEqual(p1["current_a"], 3.0)
        self.assertAlmostEqual(p1["temp_rise_c"], 10.0)

        p2 = vpr.parse_net_current_spec("+12V:5.0A@20C")
        self.assertAlmostEqual(p2["current_a"], 5.0)
        self.assertAlmostEqual(p2["temp_rise_c"], 20.0)

        for bad in ("NO_COLON", ":3A", "+5V:", "+5V:-1A", "+5V:3A@0C", "+5V:3A@150C"):
            with self.assertRaises(ValueError):
                vpr.parse_net_current_spec(bad)

        with tempfile.TemporaryDirectory(prefix="hr_vpr_json_") as d:
            fp1 = os.path.join(d, "flat.json")
            with open(fp1, "w", encoding="utf-8") as f:
                json.dump({"+5V": 3.0, "+12V": "5.0A@20C", "GND": {"current_a": 4.0, "temp_rise_c": 15.0}}, f)
            cur, dt, amb = vpr.load_currents_file(fp1)
            self.assertAlmostEqual(cur["+5V"]["current_a"], 3.0)
            self.assertAlmostEqual(cur["+12V"]["temp_rise_c"], 20.0)
            self.assertAlmostEqual(cur["GND"]["current_a"], 4.0)

            fp2 = os.path.join(d, "struct.json")
            with open(fp2, "w", encoding="utf-8") as f:
                json.dump({
                    "temp_rise_c": 12.0,
                    "ambient_temp_c": 30.0,
                    "nets": {"+3V3": 2.0},
                    "connections": [{"net": "+5V", "from": "J1-1", "to": "U1-1", "current_a": 4.5}],
                }, f)
            cur2, dt2, amb2 = vpr.load_currents_file(fp2)
            self.assertAlmostEqual(dt2, 12.0)
            self.assertAlmostEqual(amb2, 30.0)
            self.assertAlmostEqual(cur2["+5V"]["current_a"], 4.5)

    def test_offline_parser_spoke_counter_neck_and_cli(self):
        # Synthetic pre-filled .kicad_pcb with rotated footprint, via, segment, 2-spoke thermal, and pour neck.
        sample_pcb = """(kicad_pcb
\t(version 20240108)
\t(general (thickness 1.6))
\t(layers
\t\t(0 "F.Cu" signal)
\t\t(4 "In1.Cu" signal)
\t\t(2 "B.Cu" signal)
\t)
\t(setup
\t\t(stackup
\t\t\t(layer "F.Cu" (type "copper") (thickness 0.035))
\t\t\t(layer "In1.Cu" (type "copper") (thickness 0.070))
\t\t)
\t)
\t(net 0 "")
\t(net 1 "GND")
\t(net 2 "+5V")
\t(footprint "R" (at 10 10 90)
\t\t(property "Reference" "R1")
\t\t(pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "GND"))
\t)
\t(footprint "R" (at 20 10 180)
\t\t(property "Reference" "R2")
\t\t(pad "1" thru_hole oval (at 0 0 270) (size 1.6 1.2) (drill 0.8) (layers "*.Cu") (net 1 "GND"))
\t)
\t(segment (start 10 10) (end 20 10) (width 1.5) (layer "F.Cu") (net 2))
\t(via (at 15 10) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))
\t(zone (net 1) (net_name "GND") (layer "In1.Cu") (name "z_gnd")
\t\t(connect_pads (clearance 0.2))
\t\t(fill (thermal_gap 0.3) (thermal_bridge_width 0.35))
\t\t(polygon (pts (xy 1 1) (xy 29 1) (xy 29 19) (xy 1 19)))
\t\t(filled_polygon (layer "In1.Cu") (pts (xy 1 1) (xy 29 1) (xy 29 19) (xy 1 19)))
\t)
)
"""
        board = vpr.parse_kicad_pcb_text(sample_pcb)
        self.assertEqual(board["copper_layers"], ["F.Cu", "In1.Cu", "B.Cu"])
        self.assertAlmostEqual(board["copper_thickness_um"]["In1.Cu"], 70.0)
        self.assertEqual(board["thickness_source"]["In1.Cu"], "stackup")
        self.assertEqual(board["thickness_source"]["B.Cu"], "default")
        self.assertAlmostEqual(board["copper_thickness_um"]["B.Cu"], 35.0)
        self.assertEqual(len(board["pads"]), 2)
        self.assertEqual(len(board["vias"]), 1)
        self.assertEqual(len(board["zones"]), 1)

        with tempfile.TemporaryDirectory(prefix="hr_vpr_cli_") as d:
            pcb_f = os.path.join(d, "offline.kicad_pcb")
            rep_f = os.path.join(d, "audit.json")
            drc_f = os.path.join(d, "drc.json")
            with open(pcb_f, "w", encoding="utf-8") as f:
                f.write(sample_pcb)
            with open(drc_f, "w", encoding="utf-8") as f:
                json.dump({"violations": [], "unconnected_items": []}, f)
            rc = vpr.main([
                pcb_f, "--skip-refill", "--drc-json", drc_f,
                "--net-current", "GND:1.0A",
                "--net-current", "+5V:1.0A",
                "--report", rep_f,
            ])
            self.assertEqual(rc, 0)
            with open(rep_f, encoding="utf-8") as f:
                rep = json.load(f)
            self.assertTrue(rep["pass"])
            self.assertEqual(rep["summary"]["starved_thermals"], 0)

            # Error path: invalid --net-current returns exit code 1
            rc_err = vpr.main([pcb_f, "--skip-refill", "--net-current", "BAD"])
            self.assertEqual(rc_err, 1)

    def test_pr225_review_regressions_all_python_threads(self):
        """Targeted regression tests for PR #225 Copilot review threads #17-#25, #29-#33."""
        clean_drc = {"violations": [], "unconnected_items": []}

        def eval_pcb(pcb_text, *, drc=clean_drc, base_drc=None, currents=None, dt=10.0):
            board = vpr.parse_kicad_pcb_text(pcb_text)
            return vpr._evaluate_board_state(board, drc, base_drc, currents or {}, dt, 2)

        # Thread #17: Narrow copper (arc ...) in series with wide segment fails capacity audit.
        arc_pcb = """(kicad_pcb (version 20240108) (general (thickness 1.6))
            (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
            (setup (stackup (layer "F.Cu" (type "copper") (thickness 0.035))))
            (net 0 "") (net 1 "+5V")
            (segment (start 0 0) (end 10 0) (width 2.0) (layer "F.Cu") (net 1))
            (arc (start 10 0) (mid 12 1) (end 14 0) (width 0.15) (layer "F.Cu") (net 1))
        )"""
        rep_arc = eval_pcb(arc_pcb, currents={"+5V": {"net": "+5V", "current_a": 3.0, "temp_rise_c": 10.0}})
        self.assertFalse(rep_arc["pass"])
        p5_arc = next(n for n in rep_arc["nets"] if n["net"] == "+5V")
        self.assertEqual(p5_arc["status"], "fail")
        self.assertEqual(p5_arc["bottleneck"]["kind"], "arc")
        self.assertAlmostEqual(p5_arc["bottleneck"]["measured_um"], 150.0, places=1)

        # Thread #18: Per-pad (thermal_gap 0.10) smaller than zone gap (0.50) is sampled inside the pad's
        # actual 0.10 mm gap (catching a 0-spoke starved pad instead of overshooting into the pour!).
        pad_gap_pcb = """(kicad_pcb (version 20240108) (general (thickness 1.6))
            (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
            (net 0 "") (net 1 "GND")
            (footprint "FP" (at 10 10) (property "Reference" "U1")
                (pad "1" thru_hole circle (at 0 0) (size 1.0 1.0) (drill 0.5) (layers "*.Cu")
                    (net 1 "GND") (thermal_gap 0.10) (clearance 0.10))
            )
            (zone (net 1) (net_name "GND") (layer "F.Cu") (name "gnd")
                (connect_pads (clearance 0.50)) (fill (thermal_gap 0.50) (thermal_bridge_width 0.25))
                (polygon (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20)))
                (filled_polygon (layer "F.Cu") (pts
                    (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20) (xy 0 0)
                    (xy 9.35 9.35) (xy 9.35 10.65) (xy 10.65 10.65) (xy 10.65 9.35) (xy 9.35 9.35)
                ))
            )
        )"""
        rep_gap = eval_pcb(pad_gap_pcb)
        self.assertFalse(rep_gap["pass"])
        self.assertEqual(rep_gap["summary"]["starved_thermals"], 1)

        # Thread #19: Narrow 0.1 mm constriction between uniform grid lines on a 100 mm pour is caught!
        # Left lobe x=0..33 (y=0..10), narrow neck x=33..33.4 (y=4.95..5.05 -> 0.10 mm!), right lobe x=33.4..100 (y=0..10)
        neck_poly = (
            "(xy 0 0) (xy 33 0) (xy 33 4.95) (xy 33.4 4.95) (xy 33.4 0) (xy 100 0) "
            "(xy 100 10) (xy 33.4 10) (xy 33.4 5.05) (xy 33 5.05) (xy 33 10) (xy 0 10)"
        )
        neck_pcb = f"""(kicad_pcb (version 20240108) (general (thickness 1.6))
            (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
            (setup (stackup (layer "F.Cu" (type "copper") (thickness 0.035))))
            (net 0 "") (net 1 "+5V")
            (footprint "FP" (at 5 5) (property "Reference" "J1")
                (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+5V") (zone_connect 2)))
            (footprint "FP" (at 95 5) (property "Reference" "J2")
                (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+5V") (zone_connect 2)))
            (zone (net 1) (net_name "+5V") (layer "F.Cu") (name "pwr")
                (connect_pads yes (clearance 0.2))
                (polygon (pts (xy 0 0) (xy 100 0) (xy 100 10) (xy 0 10)))
                (filled_polygon (layer "F.Cu") (pts {neck_poly}))
            )
        )"""
        rep_neck = eval_pcb(neck_pcb, currents={"+5V": {"net": "+5V", "current_a": 2.0, "temp_rise_c": 10.0}})
        self.assertFalse(rep_neck["pass"])
        p5_neck = next(n for n in rep_neck["nets"] if n["net"] == "+5V")
        self.assertEqual(p5_neck["bottleneck"]["kind"], "pour_neck")
        self.assertAlmostEqual(p5_neck["bottleneck"]["measured_um"], 100.0, delta=5.0)

        # Threads #20, #23 & #29: Shared-source connection aggregation (3A+3A=6A), disjoint multi-conn unresolved,
        # invalid endpoint unresolved, and misspelled net name failing overall pass!
        conn_pcb = """(kicad_pcb (version 20240108) (general (thickness 1.6))
            (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
            (setup (stackup (layer "F.Cu" (type "copper") (thickness 0.035))))
            (net 0 "") (net 1 "+5V") (net 2 "OTHER")
            (footprint "FP" (at 5 5) (property "Reference" "U1")
                (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+5V")))
            (footprint "FP" (at 15 5) (property "Reference" "U2")
                (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+5V")))
            (footprint "FP" (at 15 15) (property "Reference" "U3")
                (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+5V")))
            (footprint "FP" (at 25 15) (property "Reference" "U4")
                (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+5V")))
            (footprint "FP" (at 25 5) (property "Reference" "X1")
                (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 2 "OTHER")))
            (segment (start 5 5) (end 15 5) (width 1.8) (layer "F.Cu") (net 1))
        )"""
        with tempfile.TemporaryDirectory(prefix="hr_vpr_conn_") as td:
            # 20a. Shared root U1-1 feeding U2-1 (3A) and U3-1 (3A) -> 6A trunk fails 1.8 mm 1 oz trace (carries ~3.2A)!
            cf_star = os.path.join(td, "star.json")
            with open(cf_star, "w", encoding="utf-8") as f:
                json.dump({
                    "connections": [
                        {"net": "+5V", "from": "U1-1", "to": "U2-1", "current_a": 3.0},
                        {"net": "+5V", "from": "U1-1", "to": "U3-1", "current_a": 3.0},
                    ]
                }, f)
            c_star, _, _ = vpr.load_currents_file(cf_star)
            r_star = eval_pcb(conn_pcb, currents=c_star)
            self.assertFalse(r_star["pass"])
            self.assertEqual(r_star["nets"][0]["status"], "fail")
            self.assertGreaterEqual(r_star["nets"][0]["declared_current_a"], 5.99)

            # 20b. Disjoint connections U1-1->U2-1 and U3-1->U4-1 -> unresolved & fails pass!
            cf_disj = os.path.join(td, "disj.json")
            with open(cf_disj, "w", encoding="utf-8") as f:
                json.dump({
                    "connections": [
                        {"net": "+5V", "from": "U1-1", "to": "U2-1", "current_a": 1.0},
                        {"net": "+5V", "from": "U3-1", "to": "U4-1", "current_a": 1.0},
                    ]
                }, f)
            c_disj, _, _ = vpr.load_currents_file(cf_disj)
            r_disj = eval_pcb(conn_pcb, currents=c_disj)
            self.assertFalse(r_disj["pass"])
            self.assertEqual(r_disj["summary"]["unresolved_declared"], 1)

            # 29. Wrong-net endpoint X1-1 on +5V -> unresolved & fails pass!
            cf_badep = os.path.join(td, "badep.json")
            with open(cf_badep, "w", encoding="utf-8") as f:
                json.dump({"connections": [{"net": "+5V", "from": "U1-1", "to": "X1-1", "current_a": 1.0}]}, f)
            c_badep, _, _ = vpr.load_currents_file(cf_badep)
            r_badep = eval_pcb(conn_pcb, currents=c_badep)
            self.assertFalse(r_badep["pass"])
            self.assertEqual(r_badep["summary"]["unresolved_declared"], 1)

            # 23. Misspelled net name with no copper -> unresolved_declared == 1 & pass == False!
            r_typo = eval_pcb(conn_pcb, currents={"+5V_TYPO": {"net": "+5V_TYPO", "current_a": 1.0, "temp_rise_c": 10.0}})
            self.assertFalse(r_typo["pass"])
            self.assertEqual(r_typo["summary"]["unresolved_declared"], 1)

        # Thread #21: Exact UUID / (ref, pad) thermal DRC attribution leaves neighboring healthy pad untouched.
        conn_hdr_pcb = """(kicad_pcb (version 20240108) (general (thickness 1.6))
            (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
            (net 0 "") (net 1 "GND")
            (footprint "Conn" (at 10 10) (property "Reference" "J1")
                (pad "1" thru_hole circle (at 0 0) (size 1.0 1.0) (drill 0.5) (layers "*.Cu") (net 1 "GND") (uuid "aaa-111"))
                (pad "2" thru_hole circle (at 1.0 0) (size 1.0 1.0) (drill 0.5) (layers "*.Cu") (net 1 "GND") (uuid "bbb-222"))
            )
            (zone (net 1) (net_name "GND") (layer "F.Cu") (name "gnd")
                (connect_pads (clearance 0.2)) (fill (thermal_gap 0.25) (thermal_bridge_width 0.3))
                (polygon (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20)))
                (filled_polygon (layer "F.Cu") (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20)))
            )
        )"""
        drc_starved_one = {
            "violations": [{
                "type": "thermal_relief_connection",
                "severity": "error",
                "description": "Thermal relief connection to zone incomplete",
                "items": [{"description": "PTH pad 1 [GND] of J1", "uuid": "aaa-111", "pos": {"x": 10.0, "y": 10.0}}],
            }],
            "unconnected_items": [],
        }
        rep_hdr = eval_pcb(conn_hdr_pcb, drc=drc_starved_one)
        self.assertEqual(len(rep_hdr["starved_thermals"]), 1)
        self.assertEqual(rep_hdr["starved_thermals"][0]["pad"], "1")
        fixed_text, actions = vpr._apply_starved_thermal_fixes(conn_hdr_pcb, rep_hdr["_raw_starved"])
        self.assertEqual(len(actions), 1)
        self.assertEqual(actions[0]["pad"], "1")
        self.assertIn('(uuid "aaa-111") (zone_connect 2)', fixed_text)
        self.assertNotIn('(uuid "bbb-222") (zone_connect 2)', fixed_text)

        # Thread #22: Serial vias vs parallel via transfer groups.
        serial_vias_pcb = """(kicad_pcb (version 20240108) (general (thickness 1.6))
            (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
            (setup (stackup
                (layer "F.Cu" (type "copper") (thickness 0.070))
                (layer "B.Cu" (type "copper") (thickness 0.070))
            ))
            (net 0 "") (net 1 "+5V")
            (segment (start 0 5) (end 5 5) (width 3.0) (layer "F.Cu") (net 1))
            (via (at 5 5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
            (segment (start 5 5) (end 15 5) (width 3.0) (layer "B.Cu") (net 1))
            (via (at 15 5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
            (segment (start 15 5) (end 20 5) (width 3.0) (layer "F.Cu") (net 1))
        )"""
        rep_ser = eval_pcb(serial_vias_pcb, currents={"+5V": {"net": "+5V", "current_a": 1.4, "temp_rise_c": 10.0}})
        self.assertFalse(rep_ser["pass"])
        via_chk_ser = next(c for c in rep_ser["nets"][0]["checks"] if c["kind"] == "via")
        self.assertEqual(via_chk_ser["placed_vias"], 1)  # 2 serial vias -> each transfer group has 1 barrel!

        parallel_vias_pcb = """(kicad_pcb (version 20240108) (general (thickness 1.6))
            (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
            (setup (stackup
                (layer "F.Cu" (type "copper") (thickness 0.070))
                (layer "B.Cu" (type "copper") (thickness 0.070))
            ))
            (net 0 "") (net 1 "+5V")
            (segment (start 0 5) (end 6 5) (width 3.0) (layer "F.Cu") (net 1))
            (via (at 5 5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
            (via (at 6 5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
            (segment (start 5 5) (end 15 5) (width 3.0) (layer "B.Cu") (net 1))
        )"""
        rep_par = eval_pcb(parallel_vias_pcb, currents={"+5V": {"net": "+5V", "current_a": 1.4, "temp_rise_c": 10.0}})
        via_chk_par = next(c for c in rep_par["nets"][0]["checks"] if c["kind"] == "via")
        self.assertEqual(via_chk_par["placed_vias"], 2)  # 2 parallel vias sharing both F.Cu & B.Cu islands!
        self.assertTrue(rep_par["pass"])

        # Thread #24: unconnected_items fails pass (and baseline diff catches new unconnected items).
        drc_unconn = {
            "violations": [],
            "unconnected_items": [{
                "type": "unconnected_items",
                "severity": "error",
                "description": "Missing connection between items",
                "items": [{"description": "Pad 1 [+5V] of U1", "uuid": "u-1"}],
            }],
        }
        rep_unc = eval_pcb(parallel_vias_pcb, drc=drc_unconn, currents={"+5V": {"net": "+5V", "current_a": 1.0, "temp_rise_c": 10.0}})
        self.assertFalse(rep_unc["pass"])
        self.assertEqual(rep_unc["summary"]["new_unconnected_items"], 1)
        # KiCad can cut a list of 499 short. The counts are then not known, and the check fails.
        other = {"type": "unconnected_items", "items": [{"description": "Pad 1 [N] of U2", "uuid": "u-2"}]}
        for opens, summary in ((498, (True, 498, 0)), (499, (False, None, None))):
            cut = {"violations": [], "unconnected_items": [other] * opens}
            rep_cut = eval_pcb(parallel_vias_pcb, drc=cut, base_drc=cut)
            self.assertEqual((rep_cut["pass"], rep_cut["summary"]["unconnected_items"],
                              rep_cut["summary"]["new_unconnected_items"]), summary)

        # Thread #25: --skip-refill without --drc-json MUST NOT return pass=True.
        with tempfile.TemporaryDirectory(prefix="hr_vpr_nodrc_") as td:
            pfile = os.path.join(td, "p.kicad_pcb")
            rfile = os.path.join(td, "r.json")
            with open(pfile, "w", encoding="utf-8") as f:
                f.write(parallel_vias_pcb)
            rc = vpr.main([pfile, "--skip-refill", "--net-current", "+5V:1.0A", "--report", rfile])
            self.assertEqual(rc, 2)
            with open(rfile, encoding="utf-8") as f:
                rep_nodrc = json.load(f)
            self.assertFalse(rep_nodrc["pass"])
            self.assertFalse(rep_nodrc["summary"]["drc_checked"])

        # Thread #30: Baseline DRC diff uses item identity signatures (swapping error A for error B is detected!).
        base_drc_swap = {
            "violations": [{
                "type": "clearance", "severity": "error", "description": "Clearance violation",
                "items": [{"description": "Track", "uuid": "old-uuid-1"}],
            }],
            "unconnected_items": [],
        }
        new_drc_swap = {
            "violations": [{
                "type": "clearance", "severity": "error", "description": "Clearance violation",
                "items": [{"description": "Track", "uuid": "new-uuid-2"}],
            }],
            "unconnected_items": [],
        }
        rep_swap = eval_pcb(parallel_vias_pcb, drc=new_drc_swap, base_drc=base_drc_swap)
        self.assertEqual(rep_swap["summary"]["new_drc_errors"], 1)
        self.assertFalse(rep_swap["pass"])

        # Thread #31: Two same-net zones on same layer where only one fills -> unfilled_zones == 1 & pass == False!
        two_zones_pcb = """(kicad_pcb (version 20240108) (general (thickness 1.6))
            (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
            (net 0 "") (net 1 "GND")
            (zone (net 1) (net_name "GND") (layer "F.Cu") (name "z1")
                (polygon (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10)))
                (filled_polygon (layer "F.Cu") (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10)))
            )
            (zone (net 1) (net_name "GND") (layer "F.Cu") (name "z2_empty")
                (polygon (pts (xy 12 0) (xy 20 0) (xy 20 10) (xy 12 10)))
            )
        )"""
        rep_tz = eval_pcb(two_zones_pcb)
        self.assertEqual(rep_tz["summary"]["unfilled_zones"], 1)
        self.assertFalse(rep_tz["pass"])

        # Thread #32: Explicit (zone_connect 0) and (connect_pads no) are skipped (never isolated/starved).
        noconn_pcb = """(kicad_pcb (version 20240108) (general (thickness 1.6))
            (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
            (net 0 "") (net 1 "GND")
            (footprint "FP" (at 5 5) (property "Reference" "U1")
                (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "GND") (zone_connect 0))
            )
            (zone (net 1) (net_name "GND") (layer "F.Cu") (name "z_no")
                (connect_pads no (clearance 0.2))
                (polygon (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10)))
                (filled_polygon (layer "F.Cu") (pts (xy 0 0) (xy 3 0) (xy 3 3) (xy 0 3)))
            )
        )"""
        rep_nc = eval_pcb(noconn_pcb)
        self.assertEqual(rep_nc["summary"]["isolated_pads"], 0)
        self.assertEqual(rep_nc["summary"]["starved_thermals"], 0)
        self.assertTrue(rep_nc["pass"])

        # Thread #33: Explicit CLI --temp-rise-c 10 overrides currents-file default temp_rise_c: 20 on
        # entries without an individual override, while preserving individual overrides!
        with tempfile.TemporaryDirectory(prefix="hr_vpr_dt_") as td:
            pfile = os.path.join(td, "t.kicad_pcb")
            dfile = os.path.join(td, "d.json")
            cfile = os.path.join(td, "c.json")
            rfile = os.path.join(td, "r.json")
            # 1.2 mm on 1 oz carries ~1.80 A @ 10 C and ~2.44 A @ 20 C -> 2.1 A passes @ 20 C, FAILS @ 10 C!
            dt_pcb = """(kicad_pcb (version 20240108) (general (thickness 1.6))
                (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
                (setup (stackup (layer "F.Cu" (type "copper") (thickness 0.035))))
                (net 0 "") (net 1 "+5V")
                (segment (start 0 0) (end 10 0) (width 1.2) (layer "F.Cu") (net 1))
            )"""
            with open(pfile, "w", encoding="utf-8") as f:
                f.write(dt_pcb)
            with open(dfile, "w", encoding="utf-8") as f:
                json.dump(clean_drc, f)
            with open(cfile, "w", encoding="utf-8") as f:
                json.dump({"temp_rise_c": 20.0, "nets": {"+5V": 2.1}}, f)

            # Without --temp-rise-c -> inherits file's 20 C -> passes!
            rc_file = vpr.main([pfile, "--skip-refill", "--drc-json", dfile, "--currents-file", cfile, "--report", rfile])
            self.assertEqual(rc_file, 0)
            # With explicit --temp-rise-c 10 -> overrides file default 20 C -> FAILS!
            rc_cli = vpr.main([
                pfile, "--skip-refill", "--drc-json", dfile, "--currents-file", cfile,
                "--temp-rise-c", "10", "--report", rfile,
            ])
            self.assertEqual(rc_cli, 2)
            with open(rfile, encoding="utf-8") as f:
                rep_dt = json.load(f)
            self.assertAlmostEqual(rep_dt["nets"][0]["temp_rise_c"], 10.0)


if __name__ == "__main__":
    unittest.main()
