#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 401: parametric IPC-7351 footprint generation verified against KiCad 10.0.9 DRC and Item 197."""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

KICAD_CLI = shutil.which("kicad-cli")
ROUTER = os.environ.get("KR_ROUTER", "")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"

# Representative presets covering all 9 Item 401 package families.
FAMILY_PRESETS = [
    ("0201", "R1"),
    ("0603", "R2"),
    ("2512", "R3"),
    ("SOT-23", "Q1"),
    ("SOT-223", "U1"),
    ("SOIC-8", "U2"),
    ("TSSOP-16", "U3"),
    ("LQFP-32", "U4"),
    ("QFN-24", "U5"),
    ("DFN-8", "U6"),
    ("BGA-64", "U7"),
    ("THT-Radial-5mm", "C1"),
    ("THT-Axial-10mm", "R4"),
    ("THT-Axial-Diode-10mm", "D1"),
    ("PinHeader-1x4", "J1"),
    ("PinHeader-2x5", "J2"),
]

DENSITIES = ("least", "nominal", "most")


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _embed_footprint(kicad_mod_text: str, ref: str, x_mm: float, y_mm: float, uid_num: int) -> str:
    lines = kicad_mod_text.splitlines()
    out = []
    uid = f"40100000-0000-4000-8000-{uid_num:012x}"
    for idx, line in enumerate(lines):
        if idx == 0:
            out.append("\t" + line)
            out.append(f'\t\t(uuid "{uid}")')
            out.append(f"\t\t(at {x_mm:.3f} {y_mm:.3f})")
            continue
        if any(tok in line for tok in ("(version ", "(generator ", "(generator_version ", "(embedded_fonts ")):
            continue
        if '"REF**"' in line:
            line = line.replace('"REF**"', f'"{ref}"')
        out.append("\t" + line)
    return "\n".join(out) + "\n"


def _build_board(embedded_blocks: list[str], width_mm: float, height_mm: float) -> str:
    header = "\n".join([
        "(kicad_pcb",
        "\t(version 20260206)",
        '\t(generator "hyperroute_item401_test")',
        '\t(generator_version "10.0")',
        "\t(general (thickness 1.6))",
        "\t(layers",
        '\t\t(0 "F.Cu" signal)',
        '\t\t(2 "B.Cu" signal)',
        '\t\t(1 "F.Mask" user)',
        '\t\t(3 "B.Mask" user)',
        '\t\t(5 "F.SilkS" user)',
        '\t\t(7 "B.SilkS" user)',
        '\t\t(13 "F.Paste" user)',
        '\t\t(15 "B.Paste" user)',
        '\t\t(25 "Edge.Cuts" user)',
        '\t\t(31 "F.CrtYd" user)',
        '\t\t(29 "B.CrtYd" user)',
        '\t\t(35 "F.Fab" user)',
        '\t\t(33 "B.Fab" user)',
        "\t)",
        "\t(setup (pad_to_mask_clearance 0))",
        '\t(net 0 "")',
        f'\t(gr_rect (start 0 0) (end {width_mm:.1f} {height_mm:.1f}) '
        '(stroke (width 0.1) (type solid)) (layer "Edge.Cuts") '
        '(uuid "40100000-0000-4000-8000-000000000001"))',
    ])
    return header + "\n" + "".join(embedded_blocks) + ")\n"


class FootprintGenTests(unittest.TestCase):
    def _require_router(self):
        if not ROUTER or not os.path.exists(ROUTER):
            msg = "Set KR_ROUTER to the built hyperroute binary"
            if REQUIRE_LIVE:
                self.fail(msg)
            self.skipTest(msg)

    def _require_kicad(self):
        if not KICAD_CLI:
            msg = "kicad-cli 10.0.9 is not on PATH"
            if REQUIRE_LIVE:
                self.fail(msg)
            self.skipTest(msg)

    def test_all_families_and_densities_deterministic_and_ipc_metrics(self):
        self._require_router()
        with tempfile.TemporaryDirectory(prefix="kr_fp_gen_") as tmp:
            for preset, _ in FAMILY_PRESETS:
                for density in DENSITIES:
                    mod_a = os.path.join(tmp, f"{preset}_{density}_a.kicad_mod")
                    mod_b = os.path.join(tmp, f"{preset}_{density}_b.kicad_mod")
                    rep_a = os.path.join(tmp, f"{preset}_{density}.json")
                    r1 = subprocess.run(
                        [ROUTER, "--gen-footprint", preset, "--ipc-density", density,
                         "--output", mod_a, "--report", rep_a],
                        capture_output=True, text=True, check=False,
                    )
                    self.assertEqual(r1.returncode, 0, f"{preset}/{density} failed: {r1.stderr}")
                    r2 = subprocess.run(
                        [ROUTER, "--gen-footprint", preset, "--ipc-density", density,
                         "--output", mod_b],
                        capture_output=True, text=True, check=False,
                    )
                    self.assertEqual(r2.returncode, 0, f"{preset}/{density} repeat failed: {r2.stderr}")

                    with open(mod_a, "rb") as fa, open(mod_b, "rb") as fb:
                        ba, bb = fa.read(), fb.read()
                    self.assertEqual(_sha256_bytes(ba), _sha256_bytes(bb),
                                     f"Non-deterministic output for {preset}/{density}")

                    with open(rep_a, encoding="utf-8") as fr:
                        metrics = json.load(fr)
                    self.assertEqual(metrics["schema_version"], 1)
                    self.assertEqual(metrics["density"], density)
                    self.assertGreaterEqual(metrics["min_silk_to_mask_clearance_mm"], 0.199,
                                            f"{preset}/{density} silk clearance too small: {metrics}")
                    self.assertGreaterEqual(metrics["min_mask_bridge_mm"], 0.099,
                                            f"{preset}/{density} mask bridge too small: {metrics}")
                    if metrics["has_thermal_pad"]:
                        self.assertGreaterEqual(metrics["thermal_paste_ratio"], 0.50)
                        self.assertLessEqual(metrics["thermal_paste_ratio"], 0.75)

    def test_live_kicad_drc_and_item197_zero_errors_all_families_all_densities(self):
        self._require_router()
        self._require_kicad()
        with tempfile.TemporaryDirectory(prefix="kr_fp_live_") as tmp:
            pretty_dir = os.path.join(tmp, "generated.pretty")
            svg_dir = os.path.join(tmp, "svg_out")
            os.makedirs(pretty_dir, exist_ok=True)
            os.makedirs(svg_dir, exist_ok=True)

            embedded = []
            uid_seq = 10
            # Place all 16 presets across all 3 densities (48 footprints) on one board.
            cols = 8
            pitch_x = 30.0
            pitch_y = 30.0
            for d_idx, density in enumerate(DENSITIES):
                for p_idx, (preset, base_ref) in enumerate(FAMILY_PRESETS):
                    mod_path = os.path.join(pretty_dir, f"{preset}_{density}.kicad_mod")
                    res = subprocess.run(
                        [ROUTER, "--gen-footprint", preset, "--ipc-density", density,
                         "--output", mod_path],
                        capture_output=True, text=True, check=False,
                    )
                    self.assertEqual(res.returncode, 0, f"gen failed for {preset}/{density}: {res.stderr}")
                    with open(mod_path, encoding="utf-8") as fm:
                        mod_text = fm.read()
                    slot = d_idx * len(FAMILY_PRESETS) + p_idx
                    col = slot % cols
                    row = slot // cols
                    x_mm = 20.0 + col * pitch_x
                    y_mm = 20.0 + row * pitch_y
                    # Unique numbered reference preserving component prefix (R, Q, U, C, D, J).
                    prefix = "".join(ch for ch in base_ref if ch.isalpha())
                    ref = f"{prefix}{slot + 1}"
                    embedded.append(_embed_footprint(mod_text, ref, x_mm, y_mm, uid_seq))
                    uid_seq += 1

            # 1. Verify KiCad 10.0.9 parses every standalone .kicad_mod file cleanly via fp export svg.
            fp_svg = subprocess.run(
                [KICAD_CLI, "fp", "export", "svg", "--output", svg_dir, pretty_dir],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(fp_svg.returncode, 0,
                             f"kicad-cli fp export svg failed:\n{fp_svg.stdout}\n{fp_svg.stderr}")

            # 2. Build synthetic .kicad_pcb and run live KiCad 10.0.9 DRC.
            pcb_path = os.path.join(tmp, "all_families.kicad_pcb")
            drc_json_path = os.path.join(tmp, "drc.json")
            with open(pcb_path, "w", encoding="utf-8") as fp_pcb:
                fp_pcb.write(_build_board(embedded, width_mm=260.0, height_mm=200.0))

            drc = subprocess.run(
                [KICAD_CLI, "pcb", "drc", "--format", "json", "--severity-all",
                 "--output", drc_json_path, pcb_path],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(drc.returncode, 0, f"kicad-cli pcb drc failed: {drc.stderr}")
            with open(drc_json_path, encoding="utf-8") as fd:
                drc_data = json.load(fd)
            violations = drc_data.get("violations", [])
            # Check specifically for zero DRC violations (courtyard, silk_over_copper,
            # solder_mask_bridge, clearance, silk_overlap, etc.).
            relevant = [v for v in violations if v.get("severity") in ("error", "warning")]
            self.assertEqual(relevant, [],
                             f"KiCad 10.0.9 DRC reported violations:\n{json.dumps(relevant, indent=2)}")

            # 3. Run HyperRoute Item 197 semantic silkscreen polarity audit on the same board.
            audit_json_path = os.path.join(tmp, "audit.json")
            aud = subprocess.run(
                [ROUTER, "--pcb-in", pcb_path, "--audit-board", "--audit-json", audit_json_path],
                capture_output=True, text=True, check=False,
            )
            self.assertIn(aud.returncode, (0, 2, 3), f"audit failed unexpectedly: {aud.stderr}")
            with open(audit_json_path, encoding="utf-8") as fa:
                audit_data = json.load(fa)
            sem = audit_data.get("semantic_silkscreen", {})
            self.assertTrue(sem.get("passed", False),
                            f"Item 197 semantic_silkscreen failed:\n{json.dumps(sem, indent=2)}")
            self.assertEqual(sem.get("findings", []), [],
                             f"Item 197 reported findings:\n{json.dumps(sem.get('findings', []), indent=2)}")
            unassessed = [d for d in sem.get("polarity_decisions", []) if d.get("polarity") == "unassessed"]
            self.assertEqual(unassessed, [],
                             f"Item 197 reported unassessed polarity decisions:\n{json.dumps(unassessed, indent=2)}")

            # 4. Negative control: overlapping courtyards on two generated QFN-24 footprints MUST
            # trigger KiCad 10.0.9's courtyards_overlap DRC check (proves F.CrtYd is active).
            qfn_path = os.path.join(pretty_dir, "QFN-24_nominal.kicad_mod")
            with open(qfn_path, encoding="utf-8") as fq:
                qfn_text = fq.read()
            overlap_pcb = os.path.join(tmp, "overlap_control.kicad_pcb")
            overlap_drc = os.path.join(tmp, "overlap_drc.json")
            with open(overlap_pcb, "w", encoding="utf-8") as fo:
                fo.write(_build_board([
                    _embed_footprint(qfn_text, "U1", 20.0, 20.0, 900),
                    _embed_footprint(qfn_text, "U2", 22.0, 20.0, 901),
                ], width_mm=60.0, height_mm=40.0))
            drc_ov = subprocess.run(
                [KICAD_CLI, "pcb", "drc", "--format", "json", "--severity-all",
                 "--output", overlap_drc, overlap_pcb],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(drc_ov.returncode, 0, f"overlap DRC failed: {drc_ov.stderr}")
            with open(overlap_drc, encoding="utf-8") as fdo:
                ov_types = {v.get("type") for v in json.load(fdo).get("violations", [])}
            self.assertIn("courtyards_overlap", ov_types,
                          f"Expected courtyards_overlap in negative control, got {sorted(ov_types)}")


if __name__ == "__main__":
    unittest.main()
