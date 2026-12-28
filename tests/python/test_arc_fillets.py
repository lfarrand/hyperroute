#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 243: checked tangent arc fillets round trip through KiCad 10.0.9.

Verifies:
- Off by default (default routes stay unchanged with zero native arcs).
- Native --pcb-out emits KiCad (arc ...) tracks with 0 DRC violations, 0 opens,
  and exact per-net and total copper lengths matching KiCad 10.0.9.
- Specctra .ses output emits chords within Item 315's 0.5 um sagitta bound and
  imports cleanly into KiCad 10.0.9 with 0 DRC violations and matching lengths.
- Differential pairs and protected nets stay unchanged.
- 1t == 4t byte-identical output on both .ses and .kicad_pcb.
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

import kicad_roundtrip as kr  # noqa: E402

try:
    import pcbnew
except Exception:  # noqa: BLE001
    pcbnew = None

REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def _find_router() -> str | None:
    env_bin = os.environ.get("KR_ROUTER")
    if env_bin and os.path.isfile(env_bin):
        return env_bin
    for rel in (
        os.path.join("build", "hyperroute"),
        os.path.join("build", "hyperroute.exe"),
        os.path.join("build", "Release", "hyperroute.exe"),
    ):
        cand = os.path.join(ROOT, rel)
        if os.path.isfile(cand):
            return cand
    return None


def _write_fixture_board(folder: str, *, tangents: bool = False) -> str:
    """Create a 2-layer KiCad 10 board with corners, an obstacle pad, and a differential pair."""
    def pad(ref: str, net_id: int, net_name: str, x: float, y: float) -> str:
        return (
            f'\t(footprint "T:P" (layer "F.Cu") (at {x:.3f} {y:.3f})\n'
            f'\t\t(property "Reference" "{ref}" (at 0 0) (layer "F.SilkS"))\n'
            f'\t\t(pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) '
            f'(layers "*.Cu" "*.Mask") (net {net_id} "{net_name}"))\n'
            f'\t)\n'
        )

    pcb_path = os.path.join(folder, "fillet_fixture.kicad_pcb")
    pro_path = os.path.join(folder, "fillet_fixture.kicad_pro")
    pcb_text = (
        '(kicad_pcb\n'
        '\t(version 20241229)\n'
        '\t(generator "pcbnew")\n'
        '\t(generator_version "10.0")\n'
        '\t(general (thickness 1.6) (legacy_teardrops no))\n'
        '\t(paper "A4")\n'
        '\t(layers\n'
        '\t\t(0 "F.Cu" signal)\n'
        '\t\t(2 "B.Cu" signal)\n'
        '\t\t(1 "F.Mask" user)\n'
        '\t\t(3 "B.Mask" user)\n'
        '\t\t(5 "F.SilkS" user)\n'
        '\t\t(25 "Edge.Cuts" user)\n'
        '\t)\n'
        '\t(setup (pad_to_mask_clearance 0))\n'
        '\t(net 0 "")\n'
        '\t(net 1 "SIG_A")\n'
        '\t(net 2 "SIG_B")\n'
        '\t(net 3 "USB_P")\n'
        '\t(net 4 "USB_N")\n'
        '\t(net 5 "OBS")\n'
        '\t(gr_rect (start 0 0) (end 30 22) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts") '
        '(uuid "00000000-0000-4000-8000-000000000001"))\n'
    )
    if tangents:
        # Each obstacle has one pin on its own net. The direct chord crosses both clearance disks.
        pcb_text += (
            pad("A1", 1, "SIG_A", 3.0, 11.0)
            + pad("A2", 1, "SIG_A", 27.0, 11.0)
            + pad("X1", 5, "OBS", 11.0, 10.9)
            + pad("X2", 2, "SIG_B", 19.0, 11.1)
        )
    else:
        pcb_text += (
            pad("A1", 1, "SIG_A", 3.0, 3.0)
            + pad("A2", 1, "SIG_A", 25.0, 12.0)
            + pad("B1", 2, "SIG_B", 3.0, 9.0)
            + pad("B2", 2, "SIG_B", 25.0, 3.0)
            + pad("P1", 3, "USB_P", 4.0, 16.0)
            + pad("P2", 3, "USB_P", 24.0, 18.0)
            + pad("N1", 4, "USB_N", 4.0, 18.0)
            + pad("N2", 4, "USB_N", 24.0, 20.0)
            + pad("X1", 5, "OBS", 14.0, 7.5)
        )
    pcb_text += ')\n'
    with open(pcb_path, "w", encoding="utf-8") as f:
        f.write(pcb_text)
    with open(pro_path, "w", encoding="utf-8") as f:
        json.dump(
            {
                "board": {
                    "design_settings": {
                        "rules": {
                            "min_clearance": 0.2,
                            "min_track_width": 0.2,
                            "min_copper_edge_clearance": 0.5,
                        }
                    }
                },
                "net_settings": {
                    "classes": [
                        {
                            "name": "Default",
                            "clearance": 0.2,
                            "track_width": 0.25,
                            "via_diameter": 0.6,
                            "via_drill": 0.3,
                        }
                    ],
                    "meta": {"version": 4},
                },
            },
            f,
            indent=2,
        )
    return pcb_path


def _parse_kicad_copper_lengths_um(pcb_text: str) -> tuple[dict[str, float], dict[str, int]]:
    """Compute exact per-net lengths (um) and arc counts from a KiCad PCB file."""
    net_names: dict[str, str] = {}
    for m in re.finditer(r'\(net\s+(\d+)\s+"([^"]*)"\)', pcb_text):
        net_names[m.group(1)] = m.group(2)

    lengths: dict[str, float] = {}
    arcs_by_net: dict[str, int] = {}

    seg_re = re.compile(
        r'\(segment\s+\(start\s+([-\d.]+)\s+([-\d.]+)\)\s+\(end\s+([-\d.]+)\s+([-\d.]+)\)'
        r'.*?\(net\s+(?:"([^"]+)"|(\d+))\)',
        re.S,
    )
    for m in seg_re.finditer(pcb_text):
        sx, sy, ex, ey = (float(m.group(i)) * 1000.0 for i in range(1, 5))
        net = m.group(5) if m.group(5) is not None else net_names.get(m.group(6), "")
        lengths[net] = lengths.get(net, 0.0) + math.hypot(ex - sx, ey - sy)

    arc_re = re.compile(
        r'\(arc\s+\(start\s+([-\d.]+)\s+([-\d.]+)\)\s+\(mid\s+([-\d.]+)\s+([-\d.]+)\)\s+'
        r'\(end\s+([-\d.]+)\s+([-\d.]+)\).*?\(net\s+(?:"([^"]+)"|(\d+))\)',
        re.S,
    )
    for m in arc_re.finditer(pcb_text):
        sx, sy, mx, my, ex, ey = (float(m.group(i)) * 1000.0 for i in range(1, 7))
        net = m.group(7) if m.group(7) is not None else net_names.get(m.group(8), "")
        ax, ay = mx - sx, my - sy
        bx, by = ex - sx, ey - sy
        det = 2.0 * (ax * by - ay * bx)
        if abs(det) <= 1e-12:
            arc_len = math.hypot(bx, by)
        else:
            aa = ax * ax + ay * ay
            bb = bx * bx + by * by
            cx = (aa * by - bb * ay) / det
            cy = (bb * ax - aa * bx) / det
            rad = math.hypot(cx, cy)
            sweep = 2.0 * math.atan2(ax * by - ay * bx, ax * (bx - ax) + ay * (by - ay))
            arc_len = rad * abs(sweep)
        lengths[net] = lengths.get(net, 0.0) + arc_len
        arcs_by_net[net] = arcs_by_net.get(net, 0) + 1
    return lengths, arcs_by_net


def _kicad_pcbnew_lengths_um(pcb_path: str) -> tuple[dict[str, float], dict[str, int]]:
    """Measure exact per-net copper lengths (um) and PCB_ARC_T counts via live KiCad 10 pcbnew."""
    board = pcbnew.LoadBoard(pcb_path)
    lengths: dict[str, float] = {}
    arcs_by_net: dict[str, int] = {}
    for track in board.GetTracks():
        t = track.Type()
        if t not in (pcbnew.PCB_TRACE_T, pcbnew.PCB_ARC_T):
            continue
        net = track.GetNetname()
        lengths[net] = lengths.get(net, 0.0) + float(track.GetLength()) / 1000.0
        if t == pcbnew.PCB_ARC_T:
            arcs_by_net[net] = arcs_by_net.get(net, 0) + 1
    return lengths, arcs_by_net


class ArcFilletsRoundTripTests(unittest.TestCase):
    def test_cli_help_documents_arc_fillets_option(self):
        router = _find_router()
        if not router:
            self.skipTest("KR_ROUTER binary not available")
        proc = subprocess.run([router, "--help"], capture_output=True, text=True, timeout=30)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("--arc-fillets", proc.stdout)

    def test_tangent_paths_after_native_and_session_import(self):
        router = _find_router()
        if not router or not shutil.which("kicad-cli") or pcbnew is None:
            if REQUIRE_LIVE:
                self.fail("The live tangent test needs the router, kicad-cli and pcbnew")
            self.skipTest("Live KiCad test unavailable")

        with tempfile.TemporaryDirectory(prefix="kr_tangent_") as td:
            source = _write_fixture_board(td, tangents=True)
            dsn = os.path.join(td, "offset.dsn")
            kr.export_for_routing(source, dsn)
            lengths = {}
            outputs = {}
            for arm, flags in (("reference", ["--taut-corridor", "--arc-fillets"]),
                               ("one", ["--tangent-paths"]), ("four", ["--tangent-paths"])):
                os.mkdir(os.path.join(td, arm))
                stem = os.path.join(td, arm, "offset")
                native, ses, report = stem + ".kicad_pcb", stem + ".ses", stem + ".json"
                imported = stem + "-ses.kicad_pcb"
                proc = subprocess.run(
                    [router, "--input", dsn, "--pcb-in", source, "--output", ses, "--pcb-out", native,
                     "--report", report, "--threads", "4" if arm == "four" else "1", *flags],
                    capture_output=True, text=True, timeout=120,
                )
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                with open(report, encoding="utf-8") as f:
                    stats = json.load(f)["arc_fillets"]
                self.assertEqual(stats["tangent_paths"], 0 if arm == "reference" else 1)
                self.assertLessEqual(stats["max_chord_error_um"], 0.5)
                if arm != "reference":
                    self.assertIn("tangent-paths accepted 1", proc.stderr)
                    self.assertNotIn("arc-fillets replaced 0 corners", proc.stderr)
                with open(native, "rb") as a, open(ses, "rb") as b:
                    outputs[arm] = a.read(), b.read(), stats
                kr.copy_project_rules(source, native)
                kr.import_ses(source, ses, imported)
                for fmt, board in (("native", native), ("session", imported)):
                    drc = kr.drc(board)
                    self.assertEqual(drc["violations"], 0, drc)
                    self.assertEqual(drc["unconnected"], 0, drc)
                    lengths_um, arcs = _kicad_pcbnew_lengths_um(board)
                    lengths[arm, fmt] = lengths_um["SIG_A"]
                    if arm != "reference":
                        self.assertEqual(arcs.get("SIG_A", 0), 2 if fmt == "native" else 0)
                        self.assertLess(lengths[arm, fmt], lengths["reference", fmt])
            self.assertEqual(outputs["one"], outputs["four"])

    def test_live_kicad_10_roundtrip_native_arcs_and_ses_chords(self):
        router = _find_router()
        kicad_cli = shutil.which("kicad-cli")
        if not router or not kicad_cli or pcbnew is None:
            msg = f"live KiCad 10 check unavailable (router={router}, kicad-cli={kicad_cli}, pcbnew={pcbnew})"
            if REQUIRE_LIVE:
                self.fail(msg)
            self.skipTest(msg)

        with tempfile.TemporaryDirectory(prefix="kr_arc_fillets_243_") as td:
            src_pcb = _write_fixture_board(td)
            src_pro = os.path.join(td, "fillet_fixture.kicad_pro")
            dsn_path = os.path.join(td, "fillet_fixture.dsn")
            kr.export_for_routing(src_pcb, dsn_path)

            # 1. Default run (option off): zero arcs and no arc_fillets report block.
            def_ses = os.path.join(td, "default.ses")
            def_pcb = os.path.join(td, "default.kicad_pcb")
            def_rep = os.path.join(td, "default.json")
            shutil.copy(src_pro, os.path.join(td, "default.kicad_pro"))
            proc_def = subprocess.run(
                [
                    router,
                    "--input", dsn_path,
                    "--pcb-in", src_pcb,
                    "--output", def_ses,
                    "--pcb-out", def_pcb,
                    "--report", def_rep,
                    "--threads", "1",
                ],
                capture_output=True,
                text=True,
                timeout=120,
            )
            self.assertEqual(proc_def.returncode, 0, proc_def.stdout + proc_def.stderr)
            with open(def_rep, encoding="utf-8") as f:
                rep_def = json.load(f)
            self.assertNotIn("arc_fillets", rep_def)
            with open(def_pcb, encoding="utf-8") as f:
                _, def_arcs = _parse_kicad_copper_lengths_um(f.read())
            self.assertEqual(sum(def_arcs.values()), 0)

            # 2. Opt-in --arc-fillets run with 1 thread and 4 threads (must be byte-identical).
            ses1 = os.path.join(td, "fillet_1t.ses")
            pcb1 = os.path.join(td, "fillet_1t.kicad_pcb")
            rep1 = os.path.join(td, "fillet_1t.json")
            shutil.copy(src_pro, os.path.join(td, "fillet_1t.kicad_pro"))

            ses4 = os.path.join(td, "fillet_4t.ses")
            pcb4 = os.path.join(td, "fillet_4t.kicad_pcb")
            rep4 = os.path.join(td, "fillet_4t.json")
            shutil.copy(src_pro, os.path.join(td, "fillet_4t.kicad_pro"))

            for threads, ses_p, pcb_p, rep_p in (
                ("1", ses1, pcb1, rep1),
                ("4", ses4, pcb4, rep4),
            ):
                proc = subprocess.run(
                    [
                        router,
                        "--input", dsn_path,
                        "--pcb-in", src_pcb,
                        "--output", ses_p,
                        "--pcb-out", pcb_p,
                        "--report", rep_p,
                        "--arc-fillets",
                        "--threads", threads,
                    ],
                    capture_output=True,
                    text=True,
                    timeout=120,
                )
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

            with open(rep1, encoding="utf-8") as f:
                j1 = json.load(f)
            with open(rep4, encoding="utf-8") as f:
                j4 = json.load(f)
            self.assertEqual(j1["arc_fillets"], j4["arc_fillets"])

            af = j1["arc_fillets"]
            self.assertGreater(af["arcs_created"], 0, f"Expected arc fillets on fixture: {af}")
            self.assertLessEqual(af["max_chord_error_um"], 0.5 + 1e-6)
            self.assertGreaterEqual(af["nets_skipped_protected"], 2)  # USB_P and USB_N
            self.assertEqual(af["nets_rejected_verifier"], 0)
            self.assertEqual(af["nets_rejected_ses"], 0)
            self.assertLess(af["length_after_um"], af["length_before_um"])

            # Byte-identical .kicad_pcb and .ses (ignoring session filename header on line 1).
            with open(pcb1, "rb") as f1, open(pcb4, "rb") as f4:
                self.assertEqual(f1.read(), f4.read())
            with open(ses1, "rb") as f1, open(ses4, "rb") as f4:
                self.assertEqual(f1.read().splitlines()[1:], f4.read().splitlines()[1:])

            # 3. Native .kicad_pcb DRC + exact net lengths in live KiCad 10.0.9.
            drc_native = kr.drc(pcb1, os.path.join(td, "native.drc.json"))
            self.assertEqual(drc_native["violations"], 0, f"Native arc PCB DRC failed: {drc_native}")
            self.assertEqual(drc_native["unconnected"], 0, f"Native arc PCB has opens: {drc_native}")

            with open(pcb1, encoding="utf-8") as f:
                parsed_len, parsed_arcs = _parse_kicad_copper_lengths_um(f.read())
            kicad_len, kicad_arcs = _kicad_pcbnew_lengths_um(pcb1)

            self.assertEqual(sum(kicad_arcs.values()), af["arcs_created"])
            self.assertEqual(kicad_arcs, parsed_arcs)
            self.assertEqual(kicad_arcs.get("USB_P", 0), 0)
            self.assertEqual(kicad_arcs.get("USB_N", 0), 0)
            self.assertAlmostEqual(sum(kicad_len.values()), af["length_after_um"], delta=2.0)
            for net_name in ("SIG_A", "SIG_B", "USB_P", "USB_N"):
                self.assertAlmostEqual(
                    kicad_len[net_name],
                    parsed_len[net_name],
                    delta=1.0,
                    msg=f"KiCad 10 length mismatch on {net_name}",
                )

            # 4. Specctra .ses live import into KiCad 10.0.9 + DRC + chorded length check.
            imp_pcb = os.path.join(td, "imported_ses.kicad_pcb")
            shutil.copy(src_pro, os.path.join(td, "imported_ses.kicad_pro"))
            kr.import_ses(src_pcb, ses1, imp_pcb)
            drc_ses = kr.drc(imp_pcb, os.path.join(td, "ses.drc.json"))
            self.assertEqual(drc_ses["violations"], 0, f"Imported SES DRC failed: {drc_ses}")
            self.assertEqual(drc_ses["unconnected"], 0, f"Imported SES has opens: {drc_ses}")

            ses_len, ses_arcs = _kicad_pcbnew_lengths_um(imp_pcb)
            self.assertEqual(sum(ses_arcs.values()), 0, "Specctra .ses must import chords, not native arcs")
            for net_name in ("SIG_A", "SIG_B", "USB_P", "USB_N"):
                self.assertAlmostEqual(
                    ses_len[net_name],
                    kicad_len[net_name],
                    delta=5.0,
                    msg=f"SES chorded length drifted from native arc length on {net_name}",
                )


if __name__ == "__main__":
    unittest.main()
