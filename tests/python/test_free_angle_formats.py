#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 244: verify that free-angle segments (10 angles) and 3 arcs survive
Specctra .ses, native .kicad_pcb, and RS-274X Gerber across HyperRoute and KiCad 10.0.9.

Offline cases run in `ctest` using `kr_tests` (via `KR_TESTS`).
Live KiCad 10.0.9 cases run whenever `kicad-cli` is available, and fail instead of
skipping when `KR_REQUIRE_LIVE=1` (as set in `.github/workflows/ci.yml`'s
`kicad-roundtrip` job).
"""
from __future__ import annotations

import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import kicad_roundtrip as kr_rt  # noqa: E402

REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def _find_kr_tests() -> str | None:
    env_bin = os.environ.get("KR_TESTS")
    if env_bin and os.path.isfile(env_bin):
        return env_bin
    for rel in (
        os.path.join("build", "tests", "kr_tests"),
        os.path.join("build", "tests", "kr_tests.exe"),
        os.path.join("build", "tests", "Release", "kr_tests.exe"),
    ):
        cand = os.path.join(ROOT, rel)
        if os.path.isfile(cand):
            return cand
    return None


def _run_dump(kr_tests: str, extra_env: dict[str, str] | None = None) -> tuple[subprocess.CompletedProcess[str], object]:
    env = os.environ.copy()
    if extra_env:
        env.update(extra_env)
    proc = subprocess.run(
        [kr_tests, "[.free_angle_dump]", "-s"],
        capture_output=True,
        text=True,
        env=env,
        timeout=60,
    )
    payload = None
    for line in proc.stdout.splitlines():
        if line.startswith("FREE_ANGLE_JSON:"):
            payload = json.loads(line[len("FREE_ANGLE_JSON:"):])
    return proc, payload


def _make_kicad_project_json(min_clearance_mm: float = 0.150, min_width_mm: float = 0.150) -> str:
    return json.dumps({
        "board": {
            "design_settings": {
                "rules": {
                    "min_clearance": min_clearance_mm,
                    "min_track_width": min_width_mm,
                    "min_copper_edge_clearance": 0.250,
                }
            }
        },
        "net_settings": {
            "classes": [
                {
                    "name": "Default",
                    "clearance": min_clearance_mm,
                    "track_width": 0.200,
                    "via_diameter": 0.600,
                    "via_drill": 0.300,
                }
            ]
        },
    }, indent=2) + "\n"


def _build_kicad_pcb(fixture: dict, *, include_copper: bool) -> str:
    """Build a valid KiCad 10 board for `fixture` (optionally stripped of tracks/arcs for SES import)."""
    nets = []
    seen = set()
    for item in fixture["segments"] + fixture["neighbor_segments"] + fixture["arcs"]:
        if item["net"] not in seen:
            seen.add(item["net"])
            nets.append(item["net"])
    net_id = {name: i + 1 for i, name in enumerate(nets)}

    lines = [
        "(kicad_pcb",
        "\t(version 20241229)",
        '\t(generator "pcbnew")',
        '\t(generator_version "10.0")',
        "\t(general",
        "\t\t(thickness 1.6)",
        "\t\t(legacy_teardrops no)",
        "\t)",
        '\t(paper "A4")',
        "\t(layers",
        '\t\t(0 "F.Cu" signal)',
        '\t\t(2 "B.Cu" signal)',
        '\t\t(25 "Edge.Cuts" user)',
        "\t)",
        "\t(setup",
        "\t\t(pad_to_mask_clearance 0)",
        "\t)",
        '\t(net 0 "")',
    ]
    for name in nets:
        lines.append(f'\t(net {net_id[name]} "{name}")')

    w_mm = fixture["width_um"] / 1000.0
    h_mm = fixture["height_um"] / 1000.0
    lines.append(
        f'\t(gr_rect (start 0 0) (end {w_mm:.6f} {h_mm:.6f}) '
        f'(stroke (width 0.1) (type solid)) (layer "Edge.Cuts") '
        f'(uuid "00000000-0000-0000-0000-000000000001"))'
    )

    if include_copper:
        uid = 100
        for s in fixture["segments"] + fixture["neighbor_segments"]:
            uid += 1
            lines.append(
                f'\t(segment (start {s["sx"]/1000.0:.6f} {s["sy"]/1000.0:.6f}) '
                f'(end {s["ex"]/1000.0:.6f} {s["ey"]/1000.0:.6f}) '
                f'(width {s["width_um"]/1000.0:.6f}) (layer "{s["layer"]}") '
                f'(net {net_id[s["net"]]}) (uuid "00000000-0000-0000-0000-{uid:012d}"))'
            )
        for a in fixture["arcs"]:
            uid += 1
            lines.append(
                f'\t(arc (start {a["sx"]/1000.0:.6f} {a["sy"]/1000.0:.6f}) '
                f'(mid {a["mx"]/1000.0:.6f} {a["my"]/1000.0:.6f}) '
                f'(end {a["ex"]/1000.0:.6f} {a["ey"]/1000.0:.6f}) '
                f'(width {a["width_um"]/1000.0:.6f}) (layer "{a["layer"]}") '
                f'(net {net_id[a["net"]]}) (uuid "00000000-0000-0000-0000-{uid:012d}"))'
            )

    lines.append(")")
    return "\n".join(lines) + "\n"


def _parse_kicad_segments_by_net(pcb_text: str) -> dict[str, list[tuple[float, float, float, float]]]:
    """Extract segment endpoints (um) grouped by net name from a KiCad board file."""
    net_names = {}
    for m in re.finditer(r'\(net\s+(\d+)\s+"([^"]*)"\)', pcb_text):
        net_names[m.group(1)] = m.group(2)

    out: dict[str, list[tuple[float, float, float, float]]] = {}
    seg_re = re.compile(
        r'\(segment\s+\(start\s+([-\d.]+)\s+([-\d.]+)\)\s+\(end\s+([-\d.]+)\s+([-\d.]+)\)'
        r'.*?\(net\s+(?:"([^"]+)"|(\d+))\)',
        re.S,
    )
    for m in seg_re.finditer(pcb_text):
        sx, sy, ex, ey = (float(m.group(i)) * 1000.0 for i in range(1, 5))
        net = m.group(5) if m.group(5) is not None else net_names.get(m.group(6), "")
        out.setdefault(net, []).append((sx, sy, ex, ey))
    return out


class FreeAngleFormatTests(unittest.TestCase):
    def test_offline_cpp_format_metrics_and_refusals(self):
        kr_tests = _find_kr_tests()
        if not kr_tests:
            self.skipTest("KR_TESTS binary not available")

        # 1. Clean 1.0 um margin fixture across all formats.
        proc, reports = _run_dump(kr_tests, {"KR_FREE_ANGLE_MARGIN_UM": "1.0"})
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIsInstance(reports, list)
        by_name = {r["format_name"]: r for r in reports}

        kicad = by_name["KiCad PCB (.kicad_pcb, 1 nm)"]
        self.assertTrue(kicad["preserves_native_arcs"])
        self.assertLessEqual(kicad["max_endpoint_error_um"], 0.001)
        self.assertLessEqual(kicad["max_arc_error_um"], 0.002)
        self.assertFalse(kicad["exceeds_1um"])
        self.assertFalse(kicad["breaks_clearance"])
        self.assertFalse(kicad["writer_refused"])

        ses_10 = by_name["Specctra SES (um 10)"]
        self.assertFalse(ses_10["preserves_native_arcs"])
        self.assertLessEqual(ses_10["max_endpoint_error_um"], 0.072)
        self.assertLessEqual(ses_10["max_arc_error_um"], 0.60)
        self.assertFalse(ses_10["exceeds_1um"])
        self.assertFalse(ses_10["breaks_clearance"])

        ses_1 = by_name["Specctra SES (um 1)"]
        self.assertTrue(ses_1["exceeds_1um"])

        ses_mil = by_name["Specctra SES (mil 10)"]
        self.assertTrue(ses_mil["exceeds_1um"])

        gbr_6 = by_name["Gerber RS-274X (4.6)"]
        self.assertTrue(gbr_6["preserves_native_arcs"])
        self.assertLessEqual(gbr_6["max_endpoint_error_um"], 0.001)
        self.assertLessEqual(gbr_6["max_arc_error_um"], 0.21)
        self.assertFalse(gbr_6["exceeds_1um"])

        gbr_3 = by_name["Gerber RS-274X (4.3)"]
        self.assertFalse(gbr_3["exceeds_1um"])

        gbr_2 = by_name["Gerber RS-274X (4.2)"]
        self.assertTrue(gbr_2["exceeds_1um"])

        # 2. Tight 0.20 um margin: SES writer must refuse because arc chording breaks clearance.
        proc_t, reports_t = _run_dump(kr_tests, {"KR_FREE_ANGLE_MARGIN_UM": "0.20"})
        self.assertEqual(proc_t.returncode, 0, proc_t.stdout + proc_t.stderr)
        by_name_t = {r["format_name"]: r for r in reports_t}
        self.assertTrue(by_name_t["Specctra SES (um 10)"]["writer_refused"])
        self.assertEqual(by_name_t["Specctra SES (um 10)"]["refusal_code"], "ses.clearance_broken")
        self.assertFalse(by_name_t["KiCad PCB (.kicad_pcb, 1 nm)"]["writer_refused"])

    def test_live_kicad_10_roundtrip_all_three_formats(self):
        kicad_cli = shutil.which("kicad-cli")
        kr_tests = _find_kr_tests()
        if not kicad_cli or not kr_tests:
            msg = f"live KiCad check unavailable (kicad-cli={kicad_cli}, kr_tests={kr_tests})"
            if REQUIRE_LIVE:
                self.fail(msg)
            self.skipTest(msg)

        with tempfile.TemporaryDirectory(prefix="kr_free_angle_244_") as td:
            # --- Part 1: Clean 1.0 um margin fixture ---
            clean_dir = os.path.join(td, "clean")
            os.makedirs(clean_dir)
            proc, _ = _run_dump(
                kr_tests,
                {"KR_FREE_ANGLE_MARGIN_UM": "1.0", "KR_FREE_ANGLE_EXPORT_DIR": clean_dir},
            )
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            with open(os.path.join(clean_dir, "fixture.json"), encoding="utf-8") as f:
                fix_clean = json.load(f)
            ses_clean = os.path.join(clean_dir, "free_angle.ses")
            self.assertTrue(os.path.isfile(ses_clean))

            # 1a. Native .kicad_pcb DRC in KiCad 10.0.9.
            pcb_clean = os.path.join(clean_dir, "free_angle.kicad_pcb")
            pro_clean = os.path.join(clean_dir, "free_angle.kicad_pro")
            with open(pcb_clean, "w", encoding="utf-8") as f:
                f.write(_build_kicad_pcb(fix_clean, include_copper=True))
            with open(pro_clean, "w", encoding="utf-8") as f:
                f.write(_make_kicad_project_json())

            drc_native = kr_rt.drc(pcb_clean, os.path.join(clean_dir, "native.drc.json"))
            self.assertEqual(drc_native["violations"], 0, f"Native KiCad PCB DRC failed: {drc_native}")
            self.assertEqual(drc_native["unconnected"], 0)

            # 1b. Specctra .ses live import into KiCad 10.0.9 + DRC + endpoint readback.
            bare_pcb = os.path.join(clean_dir, "bare.kicad_pcb")
            bare_pro = os.path.join(clean_dir, "bare.kicad_pro")
            imported_pcb = os.path.join(clean_dir, "imported.kicad_pcb")
            with open(bare_pcb, "w", encoding="utf-8") as f:
                f.write(_build_kicad_pcb(fix_clean, include_copper=False))
            with open(bare_pro, "w", encoding="utf-8") as f:
                f.write(_make_kicad_project_json())
            kr_rt.import_ses(bare_pcb, ses_clean, imported_pcb)
            drc_ses = kr_rt.drc(imported_pcb, os.path.join(clean_dir, "ses.drc.json"))
            self.assertEqual(drc_ses["violations"], 0, f"Imported SES KiCad DRC failed: {drc_ses}")

            with open(imported_pcb, encoding="utf-8") as f:
                imported_segs = _parse_kicad_segments_by_net(f.read())
            max_ses_end_err = 0.0
            for s in fix_clean["segments"]:
                segs = imported_segs.get(s["net"], [])
                self.assertEqual(len(segs), 1, f"Expected 1 imported segment for {s['net']}")
                ox0, oy0, ox1, oy1 = segs[0]
                fwd = max(math.hypot(ox0 - s["sx"], oy0 - s["sy"]), math.hypot(ox1 - s["ex"], oy1 - s["ey"]))
                rev = max(math.hypot(ox0 - s["ex"], oy0 - s["ey"]), math.hypot(ox1 - s["sx"], oy1 - s["sy"]))
                max_ses_end_err = max(max_ses_end_err, min(fwd, rev))
            self.assertLessEqual(max_ses_end_err, 0.072)
            for a in fix_clean["arcs"]:
                self.assertGreater(len(imported_segs.get(a["net"], [])), 2,
                                   f"Expected chorded polyline segments for SES arc {a['net']}")

            # 1c. Live KiCad 10.0.9 Gerber export (precision 6 and 5) + C++ gerber_reader check.
            for prec in (6, 5):
                gdir = os.path.join(clean_dir, f"gerber_{prec}")
                os.makedirs(gdir)
                subprocess.run(
                    [
                        kicad_cli, "pcb", "export", "gerbers",
                        "--layers", "F.Cu,Edge.Cuts",
                        "--precision", str(prec),
                        "--output", gdir,
                        pcb_clean,
                    ],
                    check=True,
                    capture_output=True,
                    text=True,
                )
                gtl_files = [os.path.join(gdir, fn) for fn in os.listdir(gdir) if fn.endswith(".gtl")]
                self.assertEqual(len(gtl_files), 1)
                with open(gtl_files[0], encoding="utf-8") as gf:
                    gbr_text = gf.read()
                self.assertIn("G75*", gbr_text)
                self.assertTrue("G02*" in gbr_text or "G03*" in gbr_text)

                gproc, grep = _run_dump(
                    kr_tests,
                    {
                        "KR_FREE_ANGLE_MARGIN_UM": "1.0",
                        "KR_FREE_ANGLE_GERBER_PATH": gtl_files[0],
                        "KR_FREE_ANGLE_GERBER_DEC": str(prec),
                    },
                )
                self.assertEqual(gproc.returncode, 0, gproc.stdout + gproc.stderr)
                self.assertIsInstance(grep, dict)
                self.assertTrue(grep["preserves_native_arcs"])
                self.assertFalse(grep["exceeds_1um"])
                self.assertFalse(grep["breaks_clearance"])
                if prec == 6:
                    self.assertLessEqual(grep["max_endpoint_error_um"], 0.001)
                    self.assertLessEqual(grep["max_arc_error_um"], 0.21)
                else:
                    self.assertLessEqual(grep["max_endpoint_error_um"], 0.008)
                    self.assertLessEqual(grep["max_arc_error_um"], 0.22)

            # --- Part 2: Tight 0.20 um margin proves refusal gate on default and coarse SES ---
            tight_dir = os.path.join(td, "tight")
            os.makedirs(tight_dir)
            # Checked export at default (um 10) MUST refuse because arc chording breaks 150.0 um exactly.
            proc_refuse, _ = _run_dump(
                kr_tests,
                {"KR_FREE_ANGLE_MARGIN_UM": "0.20", "KR_FREE_ANGLE_EXPORT_DIR": tight_dir},
            )
            self.assertNotEqual(proc_refuse.returncode, 0)
            self.assertIn("ses.clearance_broken", proc_refuse.stdout + proc_refuse.stderr)

            # Checked export at coarse (mil 10, > 1 um error) MUST also refuse.
            proc_refuse_mil, _ = _run_dump(
                kr_tests,
                {
                    "KR_FREE_ANGLE_MARGIN_UM": "0.20",
                    "KR_FREE_ANGLE_EXPORT_DIR": tight_dir,
                    "KR_FREE_ANGLE_SES_UNIT": "mil",
                    "KR_FREE_ANGLE_SES_VALUE": "10",
                },
            )
            self.assertNotEqual(proc_refuse_mil.returncode, 0)
            self.assertIn("ses.clearance_broken", proc_refuse_mil.stdout + proc_refuse_mil.stderr)

            # Unchecked coarse SES (mil 10) fails live KiCad 10.0.9 DRC with real clearance violations,
            # while native .kicad_pcb with native arcs passes live KiCad 10.0.9 DRC with 0 violations.
            proc_un, _ = _run_dump(
                kr_tests,
                {
                    "KR_FREE_ANGLE_MARGIN_UM": "0.20",
                    "KR_FREE_ANGLE_EXPORT_DIR": tight_dir,
                    "KR_FREE_ANGLE_SES_UNIT": "mil",
                    "KR_FREE_ANGLE_SES_VALUE": "10",
                    "KR_FREE_ANGLE_UNCHECKED_SES": "1",
                },
            )
            self.assertEqual(proc_un.returncode, 0, proc_un.stdout + proc_un.stderr)
            with open(os.path.join(tight_dir, "fixture.json"), encoding="utf-8") as f:
                fix_tight = json.load(f)

            tight_native_pcb = os.path.join(tight_dir, "native_tight.kicad_pcb")
            tight_native_pro = os.path.join(tight_dir, "native_tight.kicad_pro")
            with open(tight_native_pcb, "w", encoding="utf-8") as f:
                f.write(_build_kicad_pcb(fix_tight, include_copper=True))
            with open(tight_native_pro, "w", encoding="utf-8") as f:
                f.write(_make_kicad_project_json())
            drc_tight_native = kr_rt.drc(tight_native_pcb, os.path.join(tight_dir, "native_tight.drc.json"))
            self.assertEqual(drc_tight_native["violations"], 0, f"Tight native KiCad PCB should pass: {drc_tight_native}")

            tight_bare_pcb = os.path.join(tight_dir, "bare_tight.kicad_pcb")
            tight_bare_pro = os.path.join(tight_dir, "bare_tight.kicad_pro")
            tight_imp_pcb = os.path.join(tight_dir, "imp_tight.kicad_pcb")
            with open(tight_bare_pcb, "w", encoding="utf-8") as f:
                f.write(_build_kicad_pcb(fix_tight, include_copper=False))
            with open(tight_bare_pro, "w", encoding="utf-8") as f:
                f.write(_make_kicad_project_json())
            kr_rt.import_ses(tight_bare_pcb, os.path.join(tight_dir, "free_angle.ses"), tight_imp_pcb)
            drc_tight_ses = kr_rt.drc(tight_imp_pcb, os.path.join(tight_dir, "ses_tight.drc.json"))
            self.assertGreater(drc_tight_ses["violations"], 0,
                               "Unchecked coarse SES on 0.20 um margin must fail live KiCad 10.0.9 DRC")
            self.assertIn("clearance", drc_tight_ses["violation_types"])


if __name__ == "__main__":
    unittest.main()
