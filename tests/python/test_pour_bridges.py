#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Regression tests for Plan Item 1092: fail-closed KiCad 10.0.9 DRC completeness,
pour-island bridge accounting, legal/blocked bridges, and 1t == 4t determinism."""
from __future__ import annotations

import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import pour_bridge_check as pbc  # noqa: E402


def _make_item(desc: str, x: float = 1.0, y: float = 2.0, layer: str = "F.Cu") -> dict:
    return {"description": desc, "pos": {"x": x, "y": y}, "layers": [layer]}


def _make_drc(
    violations: list[dict] | None = None,
    unconnected: list[dict] | None = None,
    *,
    version: str = "10.0.9",
    units: str = "mm",
    included_severities: list[str] | None = None,
    ignored_checks: list[dict] | None = None,
    extra: dict | None = None,
) -> dict:
    doc = {
        "kicad_version": version,
        "coordinate_units": units,
        "included_severities": ["error", "warning", "exclusion"] if included_severities is None else included_severities,
        "ignored_checks": [] if ignored_checks is None else ignored_checks,
        "violations": [] if violations is None else violations,
        "unconnected_items": [] if unconnected is None else unconnected,
    }
    if extra:
        doc.update(extra)
    return doc


def _split_pour_fixture(blocked_back: bool = False) -> tuple[str, str]:
    """Return (dsn_text, kicad_pcb_text) for a 2-layer split ground pour fixture."""
    back_seg_dsn = (
        "    (wire (path B.Cu 400 10000 -1000 10000 -9000) (net SIG) (type protect))\n"
        if blocked_back
        else ""
    )
    back_seg_pcb = (
        '  (segment (start 10 1) (end 10 9) (width 0.4) (layer "B.Cu") (net 2))\n'
        if blocked_back
        else ""
    )
    dsn = (
        '(pcb "split_pour.dsn"\n'
        "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad \"KiCad's Pcbnew\") (host_version \"10.0.9\"))\n"
        "  (resolution um 10)\n"
        "  (unit um)\n"
        "  (structure\n"
        "    (layer F.Cu (type signal) (property (index 0)))\n"
        "    (layer B.Cu (type signal) (property (index 1)))\n"
        "    (boundary (path pcb 0 0 0 20000 0 20000 -10000 0 -10000 0 0))\n"
        "    (via \"Via[0-1]_600:300_um\")\n"
        "    (rule (width 200) (clearance 200))\n"
        "  )\n"
        "  (placement\n"
        "    (component \"T:J1\" (place J1 2000 -5000 front 0))\n"
        "    (component \"T:J2\" (place J2 18000 -5000 front 0))\n"
        "  )\n"
        "  (library\n"
        "    (image \"T:J1\" (pin \"Rect\" 1 0 0))\n"
        "    (image \"T:J2\" (pin \"Rect\" 1 0 0))\n"
        "    (padstack \"Rect\" (shape (rect F.Cu -500 -500 500 500)) (attach off))\n"
        "    (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off))\n"
        "  )\n"
        "  (network\n"
        "    (net GND (pins J1-1 J2-1))\n"
        "    (net SIG)\n"
        "    (class kicad_default \"\" GND SIG (circuit (use_via \"Via[0-1]_600:300_um\")) (rule (width 200) (clearance 200)))\n"
        "  )\n"
        "  (wiring\n"
        "    (wire (path F.Cu 400 10000 -1000 10000 -9000) (net SIG) (type protect))\n"
        + back_seg_dsn
        + "  )\n"
        ")\n"
    )
    pcb = (
        '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
        "  (general (thickness 1.6))\n"
        '  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user) (35 "F.Fab" user))\n'
        "  (setup (pad_to_mask_clearance 0))\n"
        '  (net 0 "")\n'
        '  (net 1 "GND")\n'
        '  (net 2 "SIG")\n'
        '  (gr_rect (start 0 0) (end 20 10) (stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts"))\n'
        '  (footprint "T:J1" (layer "F.Cu") (at 2 5)\n'
        '    (property "Reference" "J1" (at 0 -2 0) (layer "F.Fab")) (attr smd)\n'
        '    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net 1 "GND")))\n'
        '  (footprint "T:J2" (layer "F.Cu") (at 18 5)\n'
        '    (property "Reference" "J2" (at 0 -2 0) (layer "F.Fab")) (attr smd)\n'
        '    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net 1 "GND")))\n'
        '  (segment (start 10 1) (end 10 9) (width 0.4) (layer "F.Cu") (net 2))\n'
        + back_seg_pcb
        + '  (zone (net 1) (net_name "GND") (layer "F.Cu") (hatch edge 0.5) (connect_pads yes (clearance 0.2))\n'
        "    (min_thickness 0.2) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))\n"
        "    (polygon (pts (xy 1 1) (xy 19 1) (xy 19 9) (xy 1 9))))\n"
        ")\n"
    )
    return dsn, pcb


class PourBridgeDrcCompletenessTest(unittest.TestCase):
    def test_clean_and_new_physical_findings_across_errors_and_warnings(self):
        v_base = {
            "type": "lib_footprint_issues",
            "severity": "warning",
            "items": [_make_item("Footprint U1 {11111111-1111-1111-1111-111111111111}", 5.0, 5.0)],
        }
        v_same_new_uuid = {
            "type": "lib_footprint_issues",
            "severity": "warning",
            "items": [_make_item("Footprint U1 {22222222-2222-2222-2222-222222222222}", 5.0, 5.0)],
        }
        before = _make_drc([v_base], [{"type": "unconnected_items", "severity": "error", "items": [_make_item("Pad 1 [GND] of J1")]}])
        after_clean = _make_drc([v_same_new_uuid], [])
        res = pbc.compare_drc_reports(before, after_clean)
        self.assertTrue(res.passes)
        self.assertEqual(res.verdict, "clean")
        self.assertEqual(res.unconnected_before, 1)
        self.assertEqual(res.unconnected_after, 0)

        # New warning must fail cleanly as "new", never be ignored.
        v_warn = {"type": "track_dangling", "severity": "warning", "items": [_make_item("Track [GND]", 9.0, 5.0)]}
        res_warn = pbc.compare_drc_reports(before, _make_drc([v_same_new_uuid, v_warn], []))
        self.assertFalse(res_warn.passes)
        self.assertEqual(res_warn.verdict, "new")
        self.assertEqual(len(res_warn.new_warnings), 1)
        self.assertEqual(len(res_warn.new_errors), 0)

        # New error fails as "new".
        v_err = {"type": "clearance", "severity": "error", "items": [_make_item("Track [GND]", 10.0, 5.0)]}
        res_err = pbc.compare_drc_reports(before, _make_drc([v_same_new_uuid, v_err], []))
        self.assertFalse(res_err.passes)
        self.assertEqual(res_err.verdict, "new")
        self.assertEqual(len(res_err.new_errors), 1)

    def test_fail_closed_limits_one_below_and_at_cap(self):
        # One below cap: 498 unconnected, 498 clearance, 198 non-clearance (error + warning combined) -> clean.
        viols_ok = (
            [{"type": "clearance", "severity": "error", "items": [_make_item(f"c{i}", float(i), 1.0)]} for i in range(498)]
            + [{"type": "track_width", "severity": "error", "items": [_make_item(f"e{i}", float(i), 2.0)]} for i in range(100)]
            + [{"type": "track_width", "severity": "warning", "items": [_make_item(f"w{i}", float(i), 3.0)]} for i in range(98)]
        )
        opens_ok = [{"type": "unconnected_items", "severity": "error", "items": [_make_item(f"o{i}", float(i), 4.0)]} for i in range(498)]
        ok_doc = _make_drc(viols_ok, opens_ok)
        self.assertTrue(pbc.compare_drc_reports(ok_doc, ok_doc).passes)

        # At cap: 499 unconnected -> unknown.
        opens_cap = opens_ok + [{"type": "unconnected_items", "severity": "error", "items": [_make_item("o498", 498.0, 4.0)]}]
        r_open = pbc.compare_drc_reports(ok_doc, _make_drc(viols_ok, opens_cap))
        self.assertFalse(r_open.passes)
        self.assertEqual(r_open.verdict, "unknown")
        self.assertTrue(any("unconnected_items" in c for c in r_open.capped_types))

        # At cap: 499 clearance -> unknown.
        clr_cap = viols_ok + [{"type": "clearance", "severity": "error", "items": [_make_item("c498", 498.0, 1.0)]}]
        r_clr = pbc.compare_drc_reports(ok_doc, _make_drc(clr_cap, opens_ok))
        self.assertEqual(r_clr.verdict, "unknown")
        self.assertTrue(any("clearance" in c for c in r_clr.capped_types))

        # At cap: 199 combined error+warning of non-clearance type -> unknown.
        tw_cap = viols_ok + [{"type": "track_width", "severity": "warning", "items": [_make_item("w98", 98.0, 3.0)]}]
        r_tw = pbc.compare_drc_reports(ok_doc, _make_drc(tw_cap, opens_ok))
        self.assertEqual(r_tw.verdict, "unknown")
        self.assertTrue(any("track_width" in c for c in r_tw.capped_types))

    def test_fail_closed_malformed_version_severity_and_flags(self):
        clean = _make_drc()
        bad_cases = [
            None,
            _make_drc(version="9.0.1"),
            _make_drc(included_severities=["error"]),
            _make_drc(included_severities="error"),
            _make_drc(ignored_checks=[{"key": "unconnected_items"}]),
            _make_drc(extra={"truncated": True}),
            _make_drc(extra={"complete": False}),
            _make_drc(extra={"status": "failed"}),
            _make_drc(units="cm"),
            {"kicad_version": "10.0.9", "coordinate_units": "mm", "violations": "bad", "unconnected_items": []},
            _make_drc([{"type": "", "severity": "error", "items": [_make_item("x")]}]),
            _make_drc([{"type": "clearance", "severity": "info", "items": [_make_item("x")]}]),
            _make_drc([{"type": "clearance", "severity": "error", "items": []}]),
            _make_drc([{"type": "clearance", "severity": "error", "items": [{"description": "x", "pos": {"x": "nan", "y": 0}}]}]),
            _make_drc([{"type": "clearance", "severity": "error", "items": [{"description": "x", "pos": {"x": 1e20, "y": 0}}]}]),
        ]
        for bad in bad_cases:
            res = pbc.compare_drc_reports(clean, bad)
            self.assertEqual(res.verdict, "unknown", bad)
            self.assertFalse(res.complete)
            self.assertFalse(res.passes)
        # Exercise string-layer and single-"layer" normalization plus zero coordinate fast path.
        v_str = {
            "type": "clearance",
            "severity": "error",
            "layers": "F.Cu",
            "layer": "B.Cu",
            "items": [{"description": "Pad 1 [GND]", "pos": {"x": 0.0, "y": -1.5}, "layers": "F.Cu", "layer": "B.Cu"}],
        }
        self.assertTrue(pbc.compare_drc_reports(_make_drc([v_str]), _make_drc([v_str])).passes)

    def test_island_accounting_gained_lost_and_explained(self):
        rep = {
            "before_islands": {
                "GND": [{"pads": ["J1-1"], "fill_count": 1}, {"pads": ["J2-1"], "fill_count": 1}],
                "+3V3": [{"pads": ["U1-1", "U1-2"], "fill_count": 1}, {"pads": ["U2-1"], "fill_count": 1}],
            },
            "after_islands": {
                "GND": [{"pads": ["J1-1", "J2-1"], "fill_count": 2}],
                "+3V3": [
                    {"pads": ["U1-1", "U1-2"], "fill_count": 1},
                    {"pads": ["U2-1"], "fill_count": 1, "cause": "No legal bridge at the tested sites. clearance"},
                ],
            },
        }
        acct = pbc.summarize_island_accounting(rep)
        self.assertEqual(acct["connections_lost"], 0)
        self.assertEqual(acct["per_net"]["GND"]["connections_gained"], 1)
        self.assertEqual(acct["per_net"]["+3V3"]["connections_gained"], 0)
        self.assertEqual(acct["remaining_open_count"], 1)
        self.assertTrue(acct["all_opens_explained"])

        # Detect a split (lost connection) cleanly.
        rep_split = {
            "before_islands": {"GND": [{"pads": ["J1-1", "J2-1"], "fill_count": 1}]},
            "after_islands": {"GND": [{"pads": ["J1-1"], "fill_count": 1}, {"pads": ["J2-1"], "fill_count": 1}]},
        }
        acct_split = pbc.summarize_island_accounting(rep_split)
        self.assertEqual(acct_split["connections_lost"], 1)
        self.assertFalse(acct_split["all_opens_explained"])


class PourBridgeCliEndToEndTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.router = os.environ.get("KR_ROUTER")
        if not cls.router:
            candidate = os.path.join(ROOT, "build", "hyperroute.exe" if os.name == "nt" else "hyperroute")
            if os.path.isfile(candidate):
                cls.router = candidate
        cls.kicad_cli = shutil.which("kicad-cli")
        if not cls.kicad_cli and os.path.isfile("/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli"):
            cls.kicad_cli = "/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli"

    def _require_router(self):
        if not self.router or not os.path.isfile(self.router):
            self.skipTest("Set KR_ROUTER to the hyperroute binary")

    def _require_live_kicad_1009(self):
        self._require_router()
        if not self.kicad_cli:
            self.skipTest("kicad-cli 10.0.9 not available")
        ver = subprocess.run([self.kicad_cli, "version"], capture_output=True, text=True, check=False)
        if ver.returncode != 0 or not ver.stdout.strip().startswith("10.0.9"):
            self.skipTest(f"Requires KiCad 10.0.9 (found: {ver.stdout.strip()!r})")

    def test_pour_bridges_requires_pcb_in(self):
        self._require_router()
        proc = subprocess.run([self.router, "--input", "x.dsn", "--output", "x.ses", "--pour-bridges"],
                              capture_output=True, text=True, check=False)
        self.assertEqual(proc.returncode, 64)
        self.assertIn("--pour-bridges requires --pcb-in", proc.stderr)

    def test_failed_and_truncated_kicad_refill_fail_closed_and_keep_input_intact(self):
        self._require_router()
        dsn, pcb = _split_pour_fixture(blocked_back=False)
        with tempfile.TemporaryDirectory() as d:
            dsn_p = os.path.join(d, "board.dsn")
            pcb_p = os.path.join(d, "board.kicad_pcb")
            with open(dsn_p, "w", encoding="utf-8") as fh:
                fh.write(dsn)
            with open(pcb_p, "w", encoding="utf-8") as fh:
                fh.write(pcb)
            input_sha = pbc.sha256_file(pcb_p)

            # 1. Fake kicad-cli that fails with exit code 1.
            bad_cli = os.path.join(d, "fake_fail.sh")
            with open(bad_cli, "w", encoding="utf-8") as fh:
                fh.write("#!/bin/sh\necho 'refill crashed' >&2\nexit 1\n")
            os.chmod(bad_cli, os.stat(bad_cli).st_mode | stat.S_IXUSR)

            ses_out = os.path.join(d, "out.ses")
            pcb_out = os.path.join(d, "out.kicad_pcb")
            env = dict(os.environ, KR_KICAD_CLI=bad_cli)
            proc = subprocess.run(
                [self.router, "--input", dsn_p, "--output", ses_out, "--pcb-in", pcb_p, "--pcb-out", pcb_out,
                 "--skip-net", "GND", "--pour-bridges"],
                capture_output=True, text=True, env=env, check=False,
            )
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("--pour-bridges failed", proc.stderr)
            self.assertFalse(os.path.exists(ses_out))
            self.assertFalse(os.path.exists(pcb_out))
            self.assertEqual(pbc.sha256_file(pcb_p), input_sha)

            # 2. Fake kicad-cli that writes a truncated (499 unconnected) DRC JSON.
            trunc_cli = os.path.join(d, "fake_trunc.py")
            with open(trunc_cli, "w", encoding="utf-8") as fh:
                fh.write(
                    "#!/usr/bin/env python3\n"
                    "import json, sys\n"
                    "out = sys.argv[sys.argv.index('--output') + 1]\n"
                    "opens = [{'type': 'unconnected_items', 'severity': 'error', "
                    "'items': [{'description': f'Pad {i} [GND]', 'pos': {'x': i, 'y': 1.0}}]} for i in range(499)]\n"
                    "json.dump({'kicad_version': '10.0.9', 'coordinate_units': 'mm', "
                    "'included_severities': ['error', 'warning'], 'ignored_checks': [], "
                    "'violations': [], 'unconnected_items': opens}, open(out, 'w'))\n"
                )
            os.chmod(trunc_cli, os.stat(trunc_cli).st_mode | stat.S_IXUSR)
            env2 = dict(os.environ, KR_KICAD_CLI=trunc_cli)
            proc2 = subprocess.run(
                [self.router, "--input", dsn_p, "--output", ses_out, "--pcb-in", pcb_p, "--pcb-out", pcb_out,
                 "--skip-net", "GND", "--pour-bridges"],
                capture_output=True, text=True, env=env2, check=False,
            )
            self.assertNotEqual(proc2.returncode, 0)
            self.assertIn("reporting limit", proc2.stderr)
            self.assertFalse(os.path.exists(ses_out))
            self.assertEqual(pbc.sha256_file(pcb_p), input_sha)

            # Also test run_kicad_drc_checked rejects failing and truncated binaries.
            with self.assertRaises(RuntimeError):
                pbc.run_kicad_drc_checked(bad_cli, pcb_p, os.path.join(d, "bad.drc.json"))
            with self.assertRaises(RuntimeError):
                pbc.run_kicad_drc_checked(trunc_cli, pcb_p, os.path.join(d, "trunc.drc.json"))

    def test_live_kicad_legal_blocked_and_1t_4t_determinism(self):
        self._require_live_kicad_1009()
        env = dict(os.environ, KR_KICAD_CLI=self.kicad_cli)
        with tempfile.TemporaryDirectory() as d:
            # --- 1. Legal pour bridge + 1t == 4t byte-identity ---
            dsn, pcb = _split_pour_fixture(blocked_back=False)
            dsn_p = os.path.join(d, "legal.dsn")
            pcb_p = os.path.join(d, "legal.kicad_pcb")
            with open(dsn_p, "w", encoding="utf-8") as fh:
                fh.write(dsn)
            with open(pcb_p, "w", encoding="utf-8") as fh:
                fh.write(pcb)
            input_sha = pbc.sha256_file(pcb_p)

            # Baseline DRC on input board copy.
            base_copy = os.path.join(d, "base_legal.kicad_pcb")
            shutil.copy2(pcb_p, base_copy)
            base_drc = pbc.run_kicad_drc_checked(self.kicad_cli, base_copy, os.path.join(d, "base_legal.drc.json"))
            self.assertEqual(len(base_drc["unconnected_items"]), 1)

            ses_hashes = {}
            pcb_hashes = {}
            for threads in (1, 4):
                sub = os.path.join(d, f"legal_{threads}t")
                os.makedirs(sub)
                ses_out = os.path.join(sub, "split.ses")
                pcb_out = os.path.join(sub, "split.kicad_pcb")
                rep_out = os.path.join(sub, "report.json")
                proc = subprocess.run(
                    [self.router, "--input", dsn_p, "--output", ses_out, "--pcb-in", pcb_p, "--pcb-out", pcb_out,
                     "--report", rep_out, "--skip-net", "GND", "--pour-bridges", "--threads", str(threads)],
                    capture_output=True, text=True, env=env, check=False,
                )
                self.assertEqual(proc.returncode, 0, proc.stderr)
                ses_hashes[threads] = pbc.sha256_file(ses_out)
                pcb_hashes[threads] = pbc.sha256_file(pcb_out)
                with open(rep_out, encoding="utf-8") as fh:
                    rep = json.load(fh)
                pb = rep["pour_bridges"]
                self.assertTrue(pb["drc_complete"])
                self.assertEqual(pb["bridges_placed"], 1)
                self.assertEqual(pb["drc_before"]["unconnected"], 1)
                self.assertEqual(pb["drc_after"]["unconnected"], 0)
                self.assertEqual(pb["drc_after"]["new_errors"], 0)
                self.assertEqual(pb["drc_after"]["new_warnings"], 0)
                acct = pbc.summarize_island_accounting(pb)
                self.assertEqual(acct["connections_lost"], 0)
                self.assertEqual(acct["remaining_open_count"], 0)
                self.assertEqual(acct["per_net"]["GND"]["before_pad_islands"], 2)
                self.assertEqual(acct["per_net"]["GND"]["after_pad_islands"], 1)

                # Independent live KiCad 10.0.9 refill + DRC check on output PCB.
                out_drc = pbc.run_kicad_drc_checked(self.kicad_cli, pcb_out, os.path.join(sub, "kicad.drc.json"))
                cmp = pbc.compare_drc_reports(base_drc, out_drc)
                self.assertTrue(cmp.passes, cmp.reasons)
                self.assertEqual(cmp.unconnected_after, 0)

            self.assertEqual(ses_hashes[1], ses_hashes[4], "1t and 4t bridged .ses must match byte-for-byte")
            self.assertEqual(pcb_hashes[1], pcb_hashes[4], "1t and 4t bridged .kicad_pcb must match byte-for-byte")
            self.assertEqual(pbc.sha256_file(pcb_p), input_sha, "input board must remain intact")

            # --- 2. Without --pour-bridges: defaults untouched ---
            sub_nob = os.path.join(d, "legal_no_bridges")
            os.makedirs(sub_nob)
            rep_nob = os.path.join(sub_nob, "report.json")
            subprocess.run(
                [self.router, "--input", dsn_p, "--output", os.path.join(sub_nob, "split.ses"),
                 "--pcb-in", pcb_p, "--pcb-out", os.path.join(sub_nob, "split.kicad_pcb"),
                 "--report", rep_nob, "--skip-net", "GND", "--threads", "1"],
                capture_output=True, text=True, env=env, check=False,
            )
            with open(rep_nob, encoding="utf-8") as fh:
                self.assertNotIn("pour_bridges", json.load(fh))

            # --- 3. Blocked pour bridge: refused cleanly with explicit reason ---
            dsn_b, pcb_b = _split_pour_fixture(blocked_back=True)
            dsn_bp = os.path.join(d, "blocked.dsn")
            pcb_bp = os.path.join(d, "blocked.kicad_pcb")
            with open(dsn_bp, "w", encoding="utf-8") as fh:
                fh.write(dsn_b)
            with open(pcb_bp, "w", encoding="utf-8") as fh:
                fh.write(pcb_b)
            blocked_sha = pbc.sha256_file(pcb_bp)
            base_bcopy = os.path.join(d, "base_blocked.kicad_pcb")
            shutil.copy2(pcb_bp, base_bcopy)
            base_bdrc = pbc.run_kicad_drc_checked(self.kicad_cli, base_bcopy, os.path.join(d, "base_blocked.drc.json"))

            sub_b = os.path.join(d, "blocked_run")
            os.makedirs(sub_b)
            pcb_bout = os.path.join(sub_b, "blocked.kicad_pcb")
            rep_bout = os.path.join(sub_b, "report.json")
            subprocess.run(
                [self.router, "--input", dsn_bp, "--output", os.path.join(sub_b, "blocked.ses"),
                 "--pcb-in", pcb_bp, "--pcb-out", pcb_bout, "--report", rep_bout,
                 "--skip-net", "GND", "--pour-bridges", "--threads", "1"],
                capture_output=True, text=True, env=env, check=False,
            )
            with open(rep_bout, encoding="utf-8") as fh:
                rep_b = json.load(fh)
            pb_b = rep_b["pour_bridges"]
            self.assertTrue(pb_b["drc_complete"])
            self.assertEqual(pb_b["bridges_placed"], 0)
            acct_b = pbc.summarize_island_accounting(pb_b)
            self.assertEqual(acct_b["connections_lost"], 0)
            self.assertEqual(acct_b["remaining_open_count"], 1)
            self.assertTrue(acct_b["all_opens_explained"])
            self.assertIn("SIG", acct_b["remaining_open_islands"][0]["cause"])
            out_bdrc = pbc.run_kicad_drc_checked(self.kicad_cli, pcb_bout, os.path.join(sub_b, "kicad.drc.json"))
            cmp_b = pbc.compare_drc_reports(base_bdrc, out_bdrc)
            self.assertTrue(cmp_b.passes, cmp_b.reasons)
            self.assertEqual(pbc.sha256_file(pcb_bp), blocked_sha)


if __name__ == "__main__":
    unittest.main()
