#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 1115. Trace the dangling VCC track in the Copperhead replay.

Covers:
1. Offline verification of the Item 1115 evidence record and archived DRC reports.
2. Refusal of missing, truncated, malformed, errors-only, and KiCad-10.0.9-capped DRC reports.
3. Live KiCad 10.0.9 controlled replay of the archived Item 105 (faulty) and Item 111 (clean)
   sessions on both `pcbnew` and SWIG-free import paths.
4. Live KiCad 10.0.9 crossing fixture control WITH vs WITHOUT a connecting via.
5. Live current-default routing at 1 and 4 threads (byte-identical `.ses`, 14/14 connections on
   6 nets, 0 shorts, 0 new warnings or errors on both import paths).
"""
from __future__ import annotations

import copy
import difflib
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import drc_physical_compare as dpc  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

FIXTURE = ROOT / "bench/corpus/copperhead/test/fixtures/microboards/completion"
ITEM105_SES = ROOT / "bench/sweeps/2026-12-17_item105-copperhead/completion/board.ses"
ITEM111_SES = ROOT / "bench/sweeps/2026-12-19_item111-engine/board.ses"
SWEEP = ROOT / "bench/sweeps/2027-01-02_item1115-copperhead-vcc"


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def copy_completion_fixture(dest: Path) -> Path:
    dest.mkdir(parents=True, exist_ok=True)
    for name in ("board.kicad_pcb", "board.kicad_pro"):
        shutil.copyfile(FIXTURE / name, dest / name)
    return dest / "board.kicad_pcb"


def run_drc_severity_all(work_dir: Path, pcb_name: str, report_name: str) -> dict:
    cmd = [
        "kicad-cli", "pcb", "drc",
        "--refill-zones", "--all-track-errors", "--severity-all",
        "--format", "json", "--output", report_name, pcb_name,
    ]
    proc = rt.run_hidden(cmd, cwd=str(work_dir), capture_output=True, text=True)
    report = work_dir / report_name
    if proc.returncode != 0 or not report.is_file():
        raise AssertionError(f"kicad-cli pcb drc failed ({proc.returncode}): {proc.stderr}")
    return json.loads(report.read_text(encoding="utf-8"))


def assert_item105_dangling_vcc(case: unittest.TestCase, baseline: dict, routed: dict) -> None:
    comp = dpc.compare_reports(baseline, routed)
    case.assertEqual(comp.verdict, dpc.Verdict.NEW)
    case.assertEqual(comp.old_uuid_verdict, dpc.Verdict.CLEAN)
    case.assertEqual(len(routed["unconnected_items"]), 0)
    case.assertEqual(len(comp.new_indices), 1)
    finding = routed["violations"][comp.new_indices[0]]
    case.assertEqual(finding["type"], "track_dangling")
    case.assertEqual(finding["severity"], "warning")
    case.assertEqual(len(finding["items"]), 1)
    item = finding["items"][0]
    case.assertEqual(item["description"], "Track [VCC] on B.Cu, length 1.2728 mm")
    case.assertAlmostEqual(item["pos"]["x"], 117.8, places=4)
    case.assertAlmostEqual(item["pos"]["y"], 109.1, places=4)


class OfflineEvidenceAndRefusal(unittest.TestCase):
    def test_evidence_record_hashes_and_replays(self):
        summary_path = SWEEP / "summary.json"
        self.assertTrue(summary_path.is_file())
        self.assertTrue((SWEEP / "README.md").is_file())
        data = json.loads(summary_path.read_text(encoding="utf-8"))
        self.assertEqual(data["plan_item"], 1115)
        self.assertEqual(data["fixture"]["board_pcb_sha256"], sha256(FIXTURE / "board.kicad_pcb"))
        self.assertEqual(data["fixture"]["board_pro_sha256"], sha256(FIXTURE / "board.kicad_pro"))
        base_path = SWEEP / data["fixture"]["baseline_drc_report"]
        self.assertEqual(data["fixture"]["baseline_drc_sha256"], sha256(base_path))
        baseline = json.loads(base_path.read_text(encoding="utf-8"))
        self.assertEqual(len(baseline["unconnected_items"]), 14)

        # Archived faulty Item 105 session exposes VCC B.Cu track_dangling on both import paths.
        item105 = data["archived_replays"]["item105_faulty"]
        self.assertEqual(item105["session_sha256"], sha256(ITEM105_SES))
        for imp_mode in ("pcbnew", "swig_free"):
            row = item105["imports"][imp_mode]
            rep_path = SWEEP / row["drc_report"]
            self.assertEqual(row["drc_report_sha256"], sha256(rep_path))
            routed = json.loads(rep_path.read_text(encoding="utf-8"))
            assert_item105_dangling_vcc(self, baseline, routed)

        # Archived Item 111 clean control passes on both import paths.
        item111 = data["archived_replays"]["item111_clean"]
        self.assertEqual(item111["session_sha256"], sha256(ITEM111_SES))
        for imp_mode in ("pcbnew", "swig_free"):
            row = item111["imports"][imp_mode]
            rep_path = SWEEP / row["drc_report"]
            self.assertEqual(row["drc_report_sha256"], sha256(rep_path))
            routed = json.loads(rep_path.read_text(encoding="utf-8"))
            comp = dpc.compare_reports(baseline, routed)
            self.assertEqual(comp.verdict, dpc.Verdict.CLEAN)
            self.assertEqual(len(routed["unconnected_items"]), 0)

        # Crossing control WITH connecting via passes cleanly on both import paths.
        ctrl = data["crossing_control"]
        with_via_ses = SWEEP / ctrl["with_via_session"]
        self.assertEqual(ctrl["with_via_sha256"], sha256(with_via_ses))
        self.assertIn("(via Via[0-1]_600:300_um 1178000 -1091000)", with_via_ses.read_text(encoding="utf-8"))
        for imp_mode in ("pcbnew", "swig_free"):
            row = ctrl["with_via_imports"][imp_mode]
            rep_path = SWEEP / row["drc_report"]
            self.assertEqual(row["drc_report_sha256"], sha256(rep_path))
            routed = json.loads(rep_path.read_text(encoding="utf-8"))
            comp = dpc.compare_reports(baseline, routed)
            self.assertEqual(comp.verdict, dpc.Verdict.CLEAN)
            self.assertEqual(len(routed["unconnected_items"]), 0)

        # Current-default routes: 1t == 4t, 14/14, clean on both import paths.
        for exp_mode in ("pcbnew", "swig_free"):
            route_info = data["current_routes"][exp_mode]
            ses_path = SWEEP / route_info["saved_ses"]
            self.assertEqual(route_info["saved_ses_sha256"], sha256(ses_path))
            self.assertTrue(route_info["threads_1_and_4_identical"])
            self.assertEqual(route_info["runs"]["1"]["ses_sha256"], route_info["runs"]["4"]["ses_sha256"])
            self.assertEqual(route_info["runs"]["1"]["connections_routed"], 14)
            self.assertEqual(route_info["runs"]["1"]["connections"], 14)
            for imp_mode in ("pcbnew", "swig_free"):
                row = route_info["imports"][imp_mode]
                rep_path = SWEEP / row["drc_report"]
                self.assertEqual(row["drc_report_sha256"], sha256(rep_path))
                routed = json.loads(rep_path.read_text(encoding="utf-8"))
                comp = dpc.compare_reports(baseline, routed)
                self.assertEqual(comp.verdict, dpc.Verdict.CLEAN)
                self.assertEqual(len(routed["unconnected_items"]), 0)

        # Exact single-line diff between Item 105 faulty session and current pcbnew route.
        diff_lines = [
            ln for ln in difflib.unified_diff(
                ITEM105_SES.read_text(encoding="utf-8").splitlines(),
                (SWEEP / "current-pcbnew.ses").read_text(encoding="utf-8").splitlines(),
                lineterm="",
            )
            if ln.startswith(("+", "-")) and not ln.startswith(("+++", "---"))
        ]
        self.assertEqual(
            diff_lines,
            ["-        (wire (path B.Cu 2500  1178000 -1091000  1187000 -1082000  1312000 -1082000))"],
        )

    def test_refuses_missing_truncated_errors_only_and_capped_drc_reports(self):
        baseline = json.loads((SWEEP / "baseline.drc.json").read_text(encoding="utf-8"))
        clean = json.loads((SWEEP / "replay-item111_clean-pcbnew.drc.json").read_text(encoding="utf-8"))
        self.assertEqual(dpc.compare_reports(baseline, clean).verdict, dpc.Verdict.CLEAN)

        # Missing / null / malformed / incomplete / errors-only reports must never pass as clean.
        bad_reports = [
            None,
            {},
            {"error": "truncated json"},
            dict(copy.deepcopy(clean), included_severities=["error"]),
            {k: v for k, v in clean.items() if k != "included_severities"},
            dict(copy.deepcopy(clean), complete=False),
            dict(copy.deepcopy(clean), truncated=True),
            dict(copy.deepcopy(clean), status="incomplete"),
            dict(copy.deepcopy(clean), violations=None),
        ]
        for bad in bad_reports:
            comp = dpc.compare_reports(baseline, bad)
            self.assertEqual(comp.verdict, dpc.Verdict.UNKNOWN, f"must refuse {bad!r}")
            self.assertFalse(comp.clean)
            ev = dpc.evaluate_saved_drc({"unrouted_baseline": baseline, "drc": bad})
            self.assertEqual(ev.verdict, dpc.Verdict.UNKNOWN)
            self.assertFalse(ev.passes_gate)
            self.assertIsNone(ev.count)

        # Reaching KiCad 10.0.9's per-type reporting cap (199 for track_dangling) must refuse as UNKNOWN.
        dangling_item = {
            "type": "track_dangling",
            "severity": "warning",
            "description": "Track has unconnected end",
            "items": [{"description": "Track [VCC] on B.Cu, length 1.2728 mm", "pos": {"x": 117.8, "y": 109.1}}],
        }
        capped = copy.deepcopy(clean)
        capped["violations"] = [copy.deepcopy(dangling_item) for _ in range(dpc.DRC_TYPE_CAP)]
        comp = dpc.compare_reports(baseline, capped)
        self.assertEqual(comp.verdict, dpc.Verdict.UNKNOWN)
        self.assertIn("track_dangling", comp.capped_types)

        # Truncated JSON written by kicad-cli must evaluate to UNKNOWN (never clean / 0).
        with tempfile.TemporaryDirectory() as tmp:
            damaged = Path(tmp) / "truncated.drc.json"

            def write_truncated(cmd, **kwargs):
                damaged.write_bytes(b'{"kicad_version": "10.0.9", "violations": [')
                return subprocess.CompletedProcess(cmd, 0, "", "")

            with mock.patch.object(rt, "run_hidden", write_truncated):
                summary = rt.drc(str(Path(tmp) / "board.kicad_pcb"), str(damaged))
            self.assertTrue(summary.get("incomplete"))
            self.assertIsNone(summary.get("violations"))
            comp = dpc.compare_reports(baseline, summary)
            self.assertEqual(comp.verdict, dpc.Verdict.UNKNOWN)


class LiveCopperheadVccReplay(unittest.TestCase):
    def setUp(self):
        require = os.environ.get("KR_REQUIRE_LIVE") == "1"
        try:
            import pcbnew
        except ModuleNotFoundError as exc:
            if require or exc.name != "pcbnew":
                raise
            self.skipTest("This Python interpreter has no pcbnew module")
        if not shutil.which("kicad-cli"):
            if require:
                self.fail("kicad-cli not found on PATH")
            self.skipTest("kicad-cli not found on PATH")
        self.assertRegex(pcbnew.GetBuildVersion(), r"^10\.0\.9(?:\D|$)")
        cli = rt.run_hidden(["kicad-cli", "version"], capture_output=True, text=True, check=True)
        self.assertEqual(cli.stdout.strip(), "10.0.9")
        router = os.environ.get("KR_ROUTER")
        if not router or not Path(router).is_file():
            if require:
                self.fail("KR_ROUTER is not set to a valid hyperroute binary")
            self.skipTest("KR_ROUTER is not set")
        self.router = router
        self.tests_bin = os.environ.get("KR_TESTS")

    def test_archived_sessions_and_crossing_control_both_import_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            base_dir = root / "baseline"
            copy_completion_fixture(base_dir)
            baseline = run_drc_severity_all(base_dir, "board.kicad_pcb", "baseline.drc.json")
            self.assertEqual(len(baseline["unconnected_items"]), 14)

            # Build explicit with-via session from archived Item 105 session.
            item105_text = ITEM105_SES.read_text(encoding="utf-8")
            target = "        (wire (path B.Cu 2500  1178000 -1091000  1187000 -1082000  1312000 -1082000))\n"
            via = "        (via Via[0-1]_600:300_um 1178000 -1091000)\n"
            self.assertEqual(item105_text.count(target), 1)
            with_via_ses = root / "item105-with-via.ses"
            with_via_ses.write_text(item105_text.replace(target, target + via, 1), encoding="utf-8")

            for imp_mode, no_swig in (("pcbnew", False), ("swig_free", True)):
                reader = rt.BoardReader(no_swig=no_swig)
                with self.subTest(session="item105_faulty", import_path=imp_mode):
                    d = root / f"item105_{imp_mode}"
                    src = copy_completion_fixture(d)
                    routed = d / "board.routed.kicad_pcb"
                    rt.import_ses(str(src), str(ITEM105_SES), str(routed), reader=reader)
                    drc = run_drc_severity_all(d, "board.routed.kicad_pcb", "routed.drc.json")
                    assert_item105_dangling_vcc(self, baseline, drc)

                with self.subTest(session="item111_clean", import_path=imp_mode):
                    d = root / f"item111_{imp_mode}"
                    src = copy_completion_fixture(d)
                    routed = d / "board.routed.kicad_pcb"
                    rt.import_ses(str(src), str(ITEM111_SES), str(routed), reader=reader)
                    drc = run_drc_severity_all(d, "board.routed.kicad_pcb", "routed.drc.json")
                    comp = dpc.compare_reports(baseline, drc)
                    self.assertEqual(comp.verdict, dpc.Verdict.CLEAN, comp.reasons)
                    self.assertEqual(len(drc["unconnected_items"]), 0)

                with self.subTest(session="item105_with_via_control", import_path=imp_mode):
                    d = root / f"with_via_{imp_mode}"
                    src = copy_completion_fixture(d)
                    routed = d / "board.routed.kicad_pcb"
                    rt.import_ses(str(src), str(with_via_ses), str(routed), reader=reader)
                    drc = run_drc_severity_all(d, "board.routed.kicad_pcb", "routed.drc.json")
                    comp = dpc.compare_reports(baseline, drc)
                    self.assertEqual(comp.verdict, dpc.Verdict.CLEAN, comp.reasons)
                    self.assertEqual(len(drc["unconnected_items"]), 0)

    def test_current_default_route_1t_and_4t_both_import_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            base_dir = root / "baseline"
            copy_completion_fixture(base_dir)
            baseline = run_drc_severity_all(base_dir, "board.kicad_pcb", "baseline.drc.json")

            for exp_mode, no_swig_exp in (("pcbnew", False), ("swig_free", True)):
                edir = root / f"exp_{exp_mode}"
                src = copy_completion_fixture(edir)
                dsn = edir / "board.dsn"
                rt.export_for_routing(str(src), str(dsn), reader=rt.BoardReader(no_swig=no_swig_exp))
                rules = rt.project_rules(str(src))

                ses_bytes = {}
                for threads in (1, 4):
                    rdir = edir / f"t{threads}"
                    rdir.mkdir()
                    ses = rdir / "board.ses"
                    rep = rdir / "route.json"
                    proc = rt.run_hidden(
                        [self.router, "--input", str(dsn), "--output", str(ses), "--report", str(rep),
                         "--threads", str(threads), *rules],
                        capture_output=True, text=True,
                    )
                    self.assertEqual(proc.returncode, 0, proc.stderr)
                    report = json.loads(rep.read_text(encoding="utf-8"))
                    self.assertEqual(report["connections"], 14)
                    self.assertEqual(report["connections_routed"], 14)
                    self.assertEqual(report["nets_dropped_by_verifier"], 0)
                    self.assertEqual(report["unrouted_nets"], [])
                    ses_bytes[threads] = ses.read_bytes()

                self.assertEqual(ses_bytes[1], ses_bytes[4], f"1t vs 4t mismatch on {exp_mode} DSN")
                self.assertNotIn(b"1178000 -1091000  1187000 -1082000", ses_bytes[1])

                ses_path = edir / "t1/board.ses"
                for imp_mode, no_swig_imp in (("pcbnew", False), ("swig_free", True)):
                    with self.subTest(export=exp_mode, import_path=imp_mode):
                        idir = edir / f"imp_{imp_mode}"
                        isrc = copy_completion_fixture(idir)
                        routed = idir / "board.routed.kicad_pcb"
                        rt.import_ses(str(isrc), str(ses_path), str(routed),
                                      reader=rt.BoardReader(no_swig=no_swig_imp))
                        drc = run_drc_severity_all(idir, "board.routed.kicad_pcb", "routed.drc.json")
                        comp = dpc.compare_reports(baseline, drc)
                        self.assertEqual(comp.verdict, dpc.Verdict.CLEAN, comp.reasons)
                        self.assertEqual(len(drc["unconnected_items"]), 0)
                        if self.tests_bin and Path(self.tests_bin).is_file():
                            tsv = routed.with_suffix(".tsv")
                            env = dict(os.environ, KR_MICROBOARD=str(routed), KR_MICROBOARD_REPORT=str(tsv),
                                       KR_MICROBOARD_DSN=str(dsn), KR_MICROBOARD_RULE="")
                            chk = rt.run_hidden([self.tests_bin, "[.microboard]"], env=env,
                                                capture_output=True, text=True)
                            self.assertEqual(chk.returncode, 0, chk.stdout + chk.stderr)
                            lines = tsv.read_text(encoding="utf-8").splitlines()
                            self.assertFalse(any(ln.startswith("violation\t") for ln in lines), lines)
                            net_rows = [ln.split("\t") for ln in lines if ln.startswith("net\t")]
                            self.assertEqual(len(net_rows), 6)
                            for row in net_rows:
                                self.assertEqual(row[2], "0", row)


if __name__ == "__main__":
    unittest.main()
