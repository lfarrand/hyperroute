# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check Item 128's Kill-gate audit against the committed Item 127 ledger."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import shutil
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SWEEP_DIR = ROOT / "bench/sweeps/2026-12-20_item128-access-patterns"
AUDIT_SCRIPT = SWEEP_DIR / "audit.py"
SUMMARY_JSON = SWEEP_DIR / "summary.json"


def _load_audit_module():
    spec = importlib.util.spec_from_file_location("item128_audit", AUDIT_SCRIPT)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


audit = _load_audit_module()


class Item128KillGateTests(unittest.TestCase):
    """Verify the offline Item 128 Kill-gate counts, single row and CLI."""

    def test_kill_gate_totals_and_suite_breakdown(self):
        result = audit.build_audit(ROOT)
        self.assertEqual(result["kill_gate"]["decision"], "close_at_kill_gate")
        self.assertEqual(result["kill_gate"]["grid_only"], 1)
        self.assertEqual(result["kill_gate"]["threshold"], 20)
        self.assertFalse(result["kill_gate"]["mutual_blocking_detected"])

        totals = result["totals"]
        self.assertEqual(totals["boards"], 29)
        self.assertEqual(totals["complete_boards"], 15)
        self.assertEqual(totals["open"], 778)
        self.assertEqual(totals["grid-only"], 1)
        self.assertEqual(totals["walled"], 58)
        self.assertEqual(totals["neck-down"], 0)
        self.assertEqual(totals["other"], 719)
        self.assertEqual(totals["no_terminal"], 36)
        self.assertEqual(totals["no_terminal_grid_only"], 1)
        self.assertEqual(totals["no_terminal_walled"], 35)
        self.assertEqual(totals["full_width"], 677)
        self.assertEqual(totals["static_wall"], 58)
        self.assertEqual(totals["bare_only"], 13)
        self.assertEqual(totals["rim"], 30)

        demos = result["suites"]["demos"]
        self.assertEqual(demos["boards"], 8)
        self.assertEqual(demos["complete_boards"], 5)
        self.assertEqual(demos["open"], 30)
        self.assertEqual(demos["grid-only"], 0)
        self.assertEqual(demos["walled"], 0)
        self.assertEqual(demos["neck-down"], 0)
        self.assertEqual(demos["other"], 30)
        self.assertEqual(demos["full_width"], 30)
        self.assertEqual(demos["no_terminal"], 0)

        krt = result["suites"]["krt"]
        self.assertEqual(krt["boards"], 21)
        self.assertEqual(krt["complete_boards"], 10)
        self.assertEqual(krt["open"], 748)
        self.assertEqual(krt["grid-only"], 1)
        self.assertEqual(krt["walled"], 58)
        self.assertEqual(krt["neck-down"], 0)
        self.assertEqual(krt["other"], 689)
        self.assertEqual(krt["no_terminal"], 36)
        self.assertEqual(krt["no_terminal_grid_only"], 1)
        self.assertEqual(krt["no_terminal_walled"], 35)
        self.assertEqual(krt["full_width"], 647)

    def test_single_grid_only_row_and_neighbours(self):
        result = audit.build_audit(ROOT)
        self.assertEqual(len(result["grid_only_rows"]), 1)
        row = result["grid_only_rows"][0]
        self.assertEqual(row["board"], "rp2350_fpga_eensy_prePlane")
        self.assertEqual(row["suite"], "krt")
        self.assertEqual(row["edge"], 21)
        self.assertEqual(row["net"], "/T8F49I2X/PIN.9")
        self.assertEqual(row["component"], "RN1")
        self.assertEqual(row["pad"], "RN1-2")
        self.assertEqual(row["kind"], "SMD")
        self.assertEqual(row["cause"], "no-terminal")
        self.assertEqual(row["reason"], "no terminal")
        self.assertEqual(row["evidence"], "full-width")
        self.assertEqual(row["layer"], "F.Cu")
        self.assertEqual(row["width_um"], 200.0)
        self.assertEqual(row["narrow_um"], 200.0)
        self.assertEqual(row["stub_um"], 200.0)
        self.assertEqual(row["x0_um"], 143365.0)
        self.assertEqual(row["y0_um"], -113332.501)
        self.assertAlmostEqual(row["x1_um"], 143965.01373291016, places=6)
        self.assertEqual(row["y1_um"], -113332.501)
        self.assertEqual(row["stub_length_um"], 600.014)

        neighbours = row["same_component_open_pads"]
        self.assertEqual([n["pad"] for n in neighbours], ["RN1-3", "RN1-4"])
        self.assertTrue(all(n["access"] == "other" for n in neighbours))
        self.assertTrue(all(n["evidence"] == "full-width" for n in neighbours))

    def test_per_board_and_kind_counts_match_item127_tables(self):
        result = audit.build_audit(ROOT)
        self.assertEqual(len(result["boards"]), 29)
        self.assertEqual(sum(b["open"] for b in result["boards"]), 778)
        self.assertEqual(sum(b["grid-only"] for b in result["boards"]), 1)
        self.assertEqual(sum(b["walled"] for b in result["boards"]), 58)
        self.assertEqual(sum(b["neck-down"] for b in result["boards"]), 0)
        self.assertEqual(sum(b["other"] for b in result["boards"]), 719)

        by_kind = {k["kind"]: k for k in result["kinds"]}
        self.assertEqual(set(by_kind), {"PTH", "SMD", "connector"})
        self.assertEqual(by_kind["SMD"]["open"], 713)
        self.assertEqual(by_kind["SMD"]["grid-only"], 1)
        self.assertEqual(by_kind["SMD"]["walled"], 58)
        self.assertEqual(by_kind["PTH"]["open"], 63)
        self.assertEqual(by_kind["connector"]["open"], 2)

    def test_committed_summary_json_matches_live_audit(self):
        self.assertEqual(audit.main(["--root", str(ROOT), "--check", str(SUMMARY_JSON)]), 0)
        expected = json.loads(SUMMARY_JSON.read_text(encoding="utf-8"))

        stdout = io.StringIO()
        with contextlib.redirect_stdout(stdout):
            rc = audit.main(["--root", str(ROOT)])
        self.assertEqual(rc, 0)
        self.assertEqual(json.loads(stdout.getvalue()), expected)

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            out_path = tmp_path / "out.json"
            self.assertEqual(audit.main(["--root", str(ROOT), "--write", str(out_path)]), 0)
            self.assertEqual(out_path.read_text(encoding="utf-8"), SUMMARY_JSON.read_text(encoding="utf-8"))

            bad_path = tmp_path / "bad.json"
            bad_payload = dict(expected)
            bad_payload["item"] = 999
            bad_path.write_text(json.dumps(bad_payload), encoding="utf-8")
            stderr = io.StringIO()
            with contextlib.redirect_stderr(stderr):
                rc_bad = audit.main(["--root", str(ROOT), "--check", str(bad_path)])
            self.assertEqual(rc_bad, 1)
            self.assertIn("Mismatch", stderr.getvalue())

    def test_kill_gate_thresholds_and_reopen_rules(self):
        self.assertEqual(audit.evaluate_kill_gate(0)["decision"], "close_at_kill_gate")
        self.assertEqual(audit.evaluate_kill_gate(1)["decision"], "close_at_kill_gate")
        self.assertEqual(audit.evaluate_kill_gate(19)["decision"], "close_at_kill_gate")
        self.assertEqual(audit.evaluate_kill_gate(20)["decision"], "proceed")
        self.assertEqual(audit.evaluate_kill_gate(5, mutual_blocking_detected=True)["decision"], "proceed")

        reopen = audit.build_audit(ROOT)["large_board_reopen"]
        self.assertIn("0.5 mm", reopen["target_geometry"])
        self.assertIn("132", reopen["target_geometry"])
        self.assertEqual(len(reopen["reopen_conditions"]), 2)

    def test_validation_errors_on_corrupt_inputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            fake_root = Path(tmp)
            for rel in (audit.ITEM127_DIR / "ledger.csv", audit.ITEM127_DIR / "boards.csv",
                        audit.ITEM127_DIR / "kinds.csv", audit.PC_RECORD, audit.KRT_RECORD):
                dest = fake_root / rel
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(ROOT / rel, dest)

            # Corrupt kinds.csv open count.
            kinds_path = fake_root / audit.ITEM127_DIR / "kinds.csv"
            kinds_orig = kinds_path.read_text(encoding="utf-8")
            kinds_path.write_text(kinds_orig.replace("PTH,63,", "PTH,64,", 1), encoding="utf-8")
            with self.assertRaises(ValueError):
                audit.build_audit(fake_root)
            kinds_path.write_text(kinds_orig, encoding="utf-8")

            # Corrupt boards.csv access count while keeping open count intact.
            boards_path = fake_root / audit.ITEM127_DIR / "boards.csv"
            boards_orig = boards_path.read_text(encoding="utf-8")
            boards_path.write_text(
                boards_orig.replace("esp_prog,1,0,1,0,0,", "esp_prog,1,1,0,0,0,", 1),
                encoding="utf-8",
            )
            with self.assertRaises(ValueError):
                audit.build_audit(fake_root)

            # Corrupt boards.csv open count.
            boards_path.write_text(
                boards_orig.replace("esp_prog,1,0,1,0,0,", "esp_prog,2,0,1,0,0,", 1),
                encoding="utf-8",
            )
            with self.assertRaises(ValueError):
                audit.build_audit(fake_root)
            boards_path.write_text(boards_orig, encoding="utf-8")

            # Duplicate board name across PC and KRT records.
            pc_path = fake_root / audit.PC_RECORD
            pc_data = json.loads(pc_path.read_text(encoding="utf-8"))
            pc_data["routers"]["hyperroute"].append({"board": "esp_prog"})
            pc_path.write_text(json.dumps(pc_data), encoding="utf-8")
            with self.assertRaises(ValueError):
                audit.load_suite_map(fake_root)


if __name__ == "__main__":
    unittest.main()
