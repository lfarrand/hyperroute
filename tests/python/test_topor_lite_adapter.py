#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 505. The SES is a synthetic test input, never a TopoR measurement."""
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import topor_lite_adapter as adapter  # noqa: E402
import other_routers  # noqa: E402

FIXTURE = ROOT / "tests/fixtures/via_protection/not_stated.kicad_pcb"
OPTIONS = ["--version", "synthetic", "--license", "fixture only", "--options", "test settings",
           "--stop-rule", "one pass", "--selection-rule", "first", "--rules-match"]
WIRE = "(wire (path B.Cu 2500 100000 -50000 150000 -50000))"
SESSION = f"""(session a.ses (base_design a.dsn)
  (routes (resolution um 10) (parser (host_cad "test"))
    (library_out (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 6000 0 0))
      (shape (circle B.Cu 6000 0 0)) (attach off)))
    (network_out (net SIG (wire (path F.Cu 2500 50000 -50000 100000 -50000))
      {WIRE} (via "Via[0-1]_600:300_um" 100000 -50000)))))"""
DSN = """(pcb a.dsn (parser (string_quote ")) (structure (layer F.Cu) (layer B.Cu))
         (network (net SIG (pins U1-1 U2-1)) (net "N (1)" (pins J1-1))))"""


class Case(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.board = Path(tmp.name) / "a.kicad_pcb"
        shutil.copyfile(FIXTURE, self.board)
        self.work = self.board.parent / "run"
        self.session = self.work / "topor_lite/a.ses"

    def invoke(self, command, *args, status):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = adapter.main([command, str(self.board), str(self.work), *args])
        result = json.loads(out.getvalue())
        self.assertEqual(result["status"], status, result)
        self.assertEqual(code, int(status == "failed"))
        self.assertIs(result["speed_claim"], False)
        return result


class Offline(Case):
    def test_access_and_rules_stop_before_export(self):
        for extra, status in (([], "unavailable"), (["--exclude", "license prohibits"], "excluded"),
                              (OPTIONS[:-1], "excluded"), (OPTIONS + ["--max-pins", "0"], "failed"),
                              (["--license", "test", "--version", "1", "--rules-match"], "failed")):
            with self.subTest(extra=extra), patch.object(adapter, "referee") as probe:
                self.work = self.board.parent / str(len(extra))
                result = self.invoke("prepare", *extra, status=status)
                self.assertTrue(result["reason"])
                self.assertNotIn("rows", result)
                probe.assert_not_called()

    def test_required_tools_and_exact_versions(self):
        with patch.object(adapter, "referee", side_effect=ImportError("pcbnew missing")):
            self.assertIn("pcbnew", self.invoke("prepare", *OPTIONS, status="unavailable")["reason"])
        with patch.object(adapter, "run", return_value="10.0.9"), patch.object(adapter.rt, "_pcbnew") as api:
            api.return_value.GetBuildVersion.return_value = "10.0.9-10.0.9~ubuntu24.04.1"
            adapter.referee()
            api.return_value.GetBuildVersion.return_value = "10.0.8"
            with self.assertRaisesRegex(ValueError, "10.0.8"):
                adapter.referee()
        with patch.object(adapter.rt, "run_hidden") as run:
            run.return_value.returncode = 3
            run.return_value.stderr = "bad input"
            with self.assertRaisesRegex(RuntimeError, "exit 3: bad input"):
                adapter.run(["router"])

    def test_dimensions_and_wrong_session(self):
        self.assertEqual(adapter.dimensions(DSN), {"pins": 3, "nets": 2, "layers": 2})
        dsn = self.board.with_suffix(".dsn")
        dsn.write_text(DSN, encoding="utf-8")
        adapter.validate_session(SESSION, dsn)
        for text in ("", "(broken)", SESSION[:-1], SESSION + SESSION,
                     SESSION.replace("SIG", "unknown"), SESSION.replace("SIG", "(nested)"),
                     SESSION.replace("a.dsn", "b.dsn"),
                     SESSION.replace("network_out", "missing")):
            with self.subTest(text=text), self.assertRaises(ValueError):
                adapter.validate_session(text, dsn)

    def test_receipt_required_and_no_overwrite(self):
        self.invoke("prepare", status="unavailable")
        before = (self.work / "plan.json").read_bytes()
        self.invoke("prepare", "--exclude", "no license", status="failed")
        self.assertEqual((self.work / "plan.json").read_bytes(), before)
        self.invoke("score", "--receipt", "wrong", "--variant", "1", status="failed")


class Live(Case):
    @classmethod
    def setUpClass(cls):
        cls.exe = os.environ.get("HYPERROUTE_BIN")
        try:
            if not cls.exe or not Path(cls.exe).is_file():
                raise FileNotFoundError("Set HYPERROUTE_BIN for live tests.")
            adapter.referee()
        except (ImportError, OSError, ValueError) as exc:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                raise
            raise unittest.SkipTest(str(exc)) from exc

    def prepare(self, session=SESSION):
        ready = self.invoke("prepare", *OPTIONS, "--hyperroute", self.exe,
                            "--max-pins", "2", "--max-layers", "2", "--max-nets", "1", status="prepared")
        self.check_args = ["--receipt", ready["receipt_sha256"], "--variant", "first"]
        self.session.write_text(session, encoding="utf-8")
        return ready["plan"]

    def check(self, status):
        return self.invoke("score", *self.check_args, status=status)

    def test_known_session_replay_and_original_bytes(self):
        self.board.with_suffix(".kicad_pro").write_text(
            '{"board":{"design_settings":{"rules":{"min_clearance":0.12}}}}', encoding="utf-8")
        self.board.with_suffix(".kicad_dru").write_text("(version 1)\n", encoding="utf-8")
        before = adapter.inputs(self.board)
        plan = self.prepare()
        self.assertEqual(plan["source_sha256"], before)
        self.assertFalse(plan["speed_claim"])
        self.assertIn("--min-clearance-um", plan["hyperroute"]["options"])
        self.assertEqual(plan["topor_lite"]["selection_rule"], "first")
        self.assertEqual(plan["dimensions"], {"pins": 2, "nets": 1, "layers": 2})
        self.assertEqual(plan["input_sha256"]["a.dsn"], adapter.digest(self.session.with_suffix(".dsn")))
        self.assertFalse((self.work / "exports.json").exists())
        first = self.check("ok")
        replay = self.check("ok")
        self.assertEqual(first, replay)
        self.assertEqual(first["plan"], plan)
        exports = json.loads((self.work / "exports.json").read_text(encoding="utf-8"))
        self.assertEqual(exports["variant"], "first")
        self.assertEqual(exports["session_sha256"]["topor_lite"], adapter.digest(self.session))
        for name, row in first["rows"].items():
            self.assertEqual(row["score"]["routed"], 1)
            self.assertEqual(row["pad_groups"]["clean_connected"], 1)
            self.assertEqual(row["new_violations"], [])
            self.assertTrue(row["repeatable"])
            self.assertTrue(other_routers.check_repeatability(row, replay["rows"][name])["deterministic"])
        self.assertEqual(first["rows"]["topor_lite"]["copper"], {"tracks": 2, "vias": 1, "track_mm": 10.0})
        self.assertEqual(before, adapter.inputs(self.board))
        self.session.write_text(SESSION + "\n", encoding="utf-8")
        self.assertIn("variant or session", self.check("failed")["reason"])

    def test_limit_excludes_before_either_run(self):
        result = self.invoke("prepare", *OPTIONS, "--max-pins", "1", status="excluded")
        self.assertIn("pins: 2", result["reason"])
        self.assertNotIn("rows", result)
        self.assertFalse(self.session.parent.exists())
        self.work = self.board.parent / "missing-router"
        self.invoke("prepare", *OPTIONS, status="unavailable")

    def test_rule_without_equivalent_is_excluded(self):
        self.board.with_suffix(".kicad_dru").write_text(
            '(version 1)\n(rule "minimum" (constraint track_width (min 0.12mm)))\n', encoding="utf-8")
        result = self.invoke("prepare", *OPTIONS, "--hyperroute", self.exe, status="excluded")
        self.assertIn("track_width", result["reason"])
        self.assertFalse((self.work / "hyperroute/a.ses").exists())

    def test_changed_rules_board_dsn_plan_and_control(self):
        self.prepare()
        for path in (self.board, self.board.with_suffix(".kicad_pro"), self.session.with_suffix(".dsn"),
                     self.session.with_suffix(".kicad_pcb"), self.session.with_suffix(".kicad_dru"),
                     self.work / "hyperroute/a.ses", self.work / "plan.json", self.work / "ready.json"):
            with self.subTest(name=path.name):
                original = path.read_bytes() if path.exists() else None
                path.write_bytes(b"{}")
                self.assertNotIn("rows", self.check("failed"))
                if original is None:
                    path.unlink()
                else:
                    path.write_bytes(original)

    def test_invalid_session_does_not_hide_control(self):
        self.prepare("(broken)")
        rows = self.check("failed")["rows"]
        self.assertEqual(rows["hyperroute"]["status"], "ok")
        self.assertEqual(rows["topor_lite"]["status"], "failed")
        self.assertIn("Specctra", rows["topor_lite"]["reason"])

    def test_partial(self):
        self.prepare(SESSION.replace(WIRE, ""))
        row = self.check("partial")["rows"]["topor_lite"]
        self.assertEqual(row["status"], "partial")
        self.assertEqual(row["score"]["unconnected"], 1)
        self.assertEqual(row["pad_groups"]["open"], 1)
        self.assertFalse(row["new_violations"])

    def test_new_drc_fails_even_if_connected(self):
        self.prepare(SESSION.replace("150000 -50000", "150000 -50000 210000 -50000"))
        row = self.check("failed")["rows"]["topor_lite"]
        self.assertEqual(row["status"], "failed")
        self.assertTrue(row["new_violations"])
        self.assertEqual(row["score"]["routed"], 1)
        self.assertTrue(row["repeatable"])


if __name__ == "__main__":
    unittest.main()
