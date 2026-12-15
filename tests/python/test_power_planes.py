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
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
HIDDEN = os.path.join(ROOT, "tools", "hidden.py")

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


class PowerPlanesLiveTests(unittest.TestCase):
    def _require_live(self):
        missing = _live_missing()
        if missing:
            if REQUIRE_LIVE:
                self.fail(f"KR_REQUIRE_LIVE=1 but live prerequisites missing: {missing}")
            self.skipTest(missing)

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


if __name__ == "__main__":
    unittest.main()
